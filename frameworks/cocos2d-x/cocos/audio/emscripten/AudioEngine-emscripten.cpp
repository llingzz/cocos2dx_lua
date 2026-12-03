/****************************************************************************
 Copyright (c) 2017-2018 Xiamen Yaji Software Co., Ltd.
 
 http://www.cocos2d-x.org
 
 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:
 
 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.
 
 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.
 ****************************************************************************/

#include <cstring>
#include <cstdint>
#include "audio/emscripten/AudioEngine-emscripten.h"
#include "platform/CCFileUtils.h"

using namespace cocos2d;
using namespace cocos2d::experimental;

AudioEngineImpl * g_AudioEngineImpl = nullptr;

static void channelCallback(int channel)
{
    if (g_AudioEngineImpl) {
        g_AudioEngineImpl->onSoundFinished(channel);
    }
}

AudioEngineImpl::AudioEngineImpl()
  : _nextAudioId(1)
{
}

AudioEngineImpl::~AudioEngineImpl()
{
    uncacheAll();
    while (Mix_Init(0)) {
        Mix_Quit();
    }
    Mix_CloseAudio();
    g_AudioEngineImpl = nullptr;
}

bool AudioEngineImpl::init()
{
    mapChannelInfo.clear();
    mapChannelToId.clear();
    mapSound.clear();
    _nextAudioId = 1;

    g_AudioEngineImpl = this;
    SDL_Init(SDL_INIT_AUDIO);
    Mix_Init(MIX_INIT_MP3 | MIX_INIT_OGG);
    int ret = Mix_OpenAudio(0, 0, 0, 0);
    CC_ASSERT(ret == 0);
    Mix_AllocateChannels(MAX_AUDIOINSTANCES);
    Mix_ChannelFinished(channelCallback);
    return true;
}

Mix_Chunk * AudioEngineImpl::loadSound(const std::string &filePath)
{
    std::string fullPath = FileUtils::getInstance()->fullPathForFilename(filePath);
    auto it = mapSound.find(fullPath);
    if (it != mapSound.end()) {
        return it->second;
    }

    Mix_Chunk * sound = Mix_LoadWAV(fullPath.c_str());
    if (sound) {
        mapSound[fullPath] = sound;
    }
    return sound;
}

int AudioEngineImpl::freeOneChannel()
{
    // 先尝试停止一个非 loop 的音效
    for (auto& it : mapChannelInfo) {
        if (it.second.channel >= 0 && !it.second.loop) {
            Mix_HaltChannel(it.second.channel);  // 会触发 onSoundFinished 清理
            return 0;
        }
    }
    // 全是 loop 音效，停止第一个正在播放的
    for (auto& it : mapChannelInfo) {
        if (it.second.channel >= 0) {
            Mix_HaltChannel(it.second.channel);
            return 0;
        }
    }
    return -1;
}

int AudioEngineImpl::play2d(const std::string &fileFullPath, bool loop, float volume)
{
    Mix_Chunk * sound = loadSound(fileFullPath);
    if (!sound) {
        printf("[Audio] play2d FAILED to load: %s\n", fileFullPath.c_str());
        return AudioEngine::INVALID_AUDIO_ID;
    }

    volume = volume > 1.0f ? 1.0f : (volume < 0.0f ? 0.0f : volume);

    int channel = Mix_PlayChannel(-1, sound, loop ? -1 : 0);
    if (channel < 0) {
        // 没有空闲 channel，强制释放一个再试
        if (freeOneChannel() == 0) {
            channel = Mix_PlayChannel(-1, sound, loop ? -1 : 0);
        }
        if (channel < 0) {
            printf("[Audio] play2d no free channel: %s\n", fileFullPath.c_str());
            return AudioEngine::INVALID_AUDIO_ID;
        }
    }

    // 分配新的 audioID
    int audioID = _nextAudioId++;

    ChannelInfo info;
    info.id = audioID;
    info.path = fileFullPath;
    info.sound = sound;
    info.channel = channel;
    info.loop = loop;
    info.volume = volume;
    info.callback = nullptr;

    mapChannelInfo[audioID] = info;
    mapChannelToId[channel] = audioID;

    Mix_Volume(channel, static_cast<int>(volume * MIX_MAX_VOLUME));

    AudioEngine::_audioIDInfoMap[audioID].state = AudioEngine::AudioState::PLAYING;

    // int size = AudioEngine::_audioIDInfoMap.size();
    // log("play2d: %s, loop: %d, channel: %d, audioID: %d, size: %d", fileFullPath.c_str(), loop, channel, audioID, size);
    return audioID;
}

void AudioEngineImpl::setVolume(int audioID, float volume)
{
    auto it = mapChannelInfo.find(audioID);
    if (it == mapChannelInfo.end()) {
        printf("AudioEngineImpl::setVolume: invalid audioID: %d\n", audioID);
        return;
    }
    volume = volume > 1.0f ? 1.0f : (volume < 0.0f ? 0.0f : volume);
    it->second.volume = volume;
    if (it->second.channel >= 0) {
        Mix_Volume(it->second.channel, static_cast<int>(volume * MIX_MAX_VOLUME));
    }
}

void AudioEngineImpl::setLoop(int audioID, bool loop)
{
    auto it = mapChannelInfo.find(audioID);
    if (it == mapChannelInfo.end()) {
        printf("AudioEngineImpl::setLoop: invalid audioID: %d\n", audioID);
        return;
    }
    it->second.loop = loop;
    // 注意：SDL_mixer 不支持动态修改已在播放的 channel 的循环属性
    // 只有下次播放才会生效
}

bool AudioEngineImpl::pause(int audioID)
{
    auto it = mapChannelInfo.find(audioID);
    if (it == mapChannelInfo.end() || it->second.channel < 0) {
        return false;
    }
    Mix_Pause(it->second.channel);
    AudioEngine::_audioIDInfoMap[audioID].state = AudioEngine::AudioState::PAUSED;
    return true;
}

bool AudioEngineImpl::resume(int audioID)
{
    auto it = mapChannelInfo.find(audioID);
    if (it == mapChannelInfo.end()) {
        printf("AudioEngineImpl::resume: invalid audioID: %d\n", audioID);
        return false;
    }

    ChannelInfo& info = it->second;

    if (info.channel < 0) {
        // 之前播放已结束，重新启动
        int channel = Mix_PlayChannel(-1, info.sound, info.loop ? -1 : 0);
        if (channel < 0) {
            if (freeOneChannel() == 0) {
                channel = Mix_PlayChannel(-1, info.sound, info.loop ? -1 : 0);
            }
            if (channel < 0) return false;
        }
        info.channel = channel;
        mapChannelToId[channel] = audioID;
        Mix_Volume(channel, static_cast<int>(info.volume * MIX_MAX_VOLUME));
    } else {
        Mix_Resume(info.channel);
    }

    AudioEngine::_audioIDInfoMap[audioID].state = AudioEngine::AudioState::PLAYING;
    return true;
}

bool AudioEngineImpl::stop(int audioID)
{
    auto it = mapChannelInfo.find(audioID);
    if (it == mapChannelInfo.end()) {
        return false;
    }
    if (it->second.channel >= 0) {
        Mix_HaltChannel(it->second.channel);
        // onSoundFinished 会负责清理
    } else {
        // 已结束的实例直接移除
        mapChannelInfo.erase(it);
        AudioEngine::remove(audioID);
    }
    return true;
}

void AudioEngineImpl::stopAll()
{
    Mix_HaltChannel(-1);  // onSoundFinished 会负责每个 channel 的清理
}

float AudioEngineImpl::getDuration(int audioID)
{
    return AudioEngine::TIME_UNKNOWN;
}

float AudioEngineImpl::getCurrentTime(int audioID)
{
    return AudioEngine::TIME_UNKNOWN;
}

bool AudioEngineImpl::setCurrentTime(int audioID, float time)
{
    return false;
}

void AudioEngineImpl::setFinishCallback(int audioID, const std::function<void (int, const std::string &)> &callback)
{
    auto it = mapChannelInfo.find(audioID);
    if (it == mapChannelInfo.end()) {
        printf("AudioEngineImpl::setFinishCallback: invalid audioID: %d\n", audioID);
        return;
    }
    it->second.callback = callback;
}

void AudioEngineImpl::onSoundFinished(int channel)
{
    auto chIt = mapChannelToId.find(channel);
    if (chIt == mapChannelToId.end()) return;

    int audioID = chIt->second;
    mapChannelToId.erase(chIt);

    auto it = mapChannelInfo.find(audioID);
    if (it == mapChannelInfo.end()) return;

    // 保存回调，避免在回调执行中 mapChannelInfo 被修改导致迭代器失效
    auto callback = it->second.callback;
    std::string path = it->second.path;

    it->second.channel = -1;

    // 播放结束后移除实例（释放 audioID），保持 mapChannelInfo 简洁
    mapChannelInfo.erase(it);
    AudioEngine::remove(audioID);

    if (callback) {
        callback(audioID, path);
    }
}

void AudioEngineImpl::uncache(const std::string& path)
{
    std::string fullPath = FileUtils::getInstance()->fullPathForFilename(path);
    auto it = mapSound.find(fullPath);
    if (it != mapSound.end()) {
        // 先停止所有用这个 chunk 的音效
        for (auto cit = mapChannelInfo.begin(); cit != mapChannelInfo.end(); ) {
            if (cit->second.sound == it->second) {
                int audioID = cit->first;
                if (cit->second.channel >= 0) {
                    Mix_HaltChannel(cit->second.channel);
                    mapChannelToId.erase(cit->second.channel);
                }
                cit = mapChannelInfo.erase(cit);
                AudioEngine::remove(audioID);
            } else {
                ++cit;
            }
        }
        if (it->second) {
            Mix_FreeChunk(it->second);
        }
        mapSound.erase(it);
    }
}

void AudioEngineImpl::uncacheAll()
{
    Mix_HaltChannel(-1);
    mapChannelInfo.clear();
    mapChannelToId.clear();
    for (auto& it : mapSound) {
        if (it.second) {
            Mix_FreeChunk(it.second);
        }
    }
    mapSound.clear();
    AudioEngine::_audioIDInfoMap.clear();
}

int AudioEngineImpl::preload(const std::string& filePath, const std::function<void(bool isSuccess)>& callback)
{
    Mix_Chunk * sound = loadSound(filePath);
    bool success = (sound != nullptr);
    if (callback) {
        callback(success);
    }
    // preload 不再创建 audioID 实例，只做文件预加载
    return success ? 0 : AudioEngine::INVALID_AUDIO_ID;
}