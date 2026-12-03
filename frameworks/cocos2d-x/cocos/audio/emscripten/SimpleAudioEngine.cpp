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

#include <iostream>

#include "audio/include/SimpleAudioEngine.h"
#include "audio/include/AudioEngine.h"
#include "platform/CCFileUtils.h"
#include <SDL/SDL.h>
#include <SDL/SDL_mixer.h>

using namespace CocosDenshion;
using namespace cocos2d;
using namespace cocos2d::experimental;

struct SimpleAudioEngineEmscripten {
    SimpleAudioEngine * engine = nullptr;
    int musicid;
    float effectsvolume;
    float musicvolume;
    std::string musicpath;
    Mix_Music * music = nullptr;
    bool musicPlaying = false;
};

SimpleAudioEngineEmscripten * g_SimpleAudioEngineEmscripten = nullptr;

SimpleAudioEngine* SimpleAudioEngine::getInstance()
{
    if (!g_SimpleAudioEngineEmscripten) {
        g_SimpleAudioEngineEmscripten = new SimpleAudioEngineEmscripten();
        g_SimpleAudioEngineEmscripten->engine = new SimpleAudioEngine();
    }
    return g_SimpleAudioEngineEmscripten->engine;
}

void SimpleAudioEngine::end()
{
    if (g_SimpleAudioEngineEmscripten) {
        delete g_SimpleAudioEngineEmscripten->engine;
        delete g_SimpleAudioEngineEmscripten;
    }
    g_SimpleAudioEngineEmscripten = nullptr;
}

SimpleAudioEngine::SimpleAudioEngine()
{
    g_SimpleAudioEngineEmscripten->musicid = -1;
    g_SimpleAudioEngineEmscripten->effectsvolume = 1.0f;
    g_SimpleAudioEngineEmscripten->musicvolume = 1.0f;
}

SimpleAudioEngine::~SimpleAudioEngine()
{
}

void SimpleAudioEngine::preloadBackgroundMusic(const char* filePath)
{
    std::string fullPath = FileUtils::getInstance()->fullPathForFilename(filePath);
    if (g_SimpleAudioEngineEmscripten->music) {
        Mix_FreeMusic(g_SimpleAudioEngineEmscripten->music);
    }
    g_SimpleAudioEngineEmscripten->music = Mix_LoadMUS(fullPath.c_str());
    g_SimpleAudioEngineEmscripten->musicpath = filePath;
    // if (!g_SimpleAudioEngineEmscripten->music) {
    //     printf("[Audio] Mix_LoadMUS FAILED: %s, error: %s\n", fullPath.c_str(), Mix_GetError());
    // } else {
    //     printf("[Audio] Mix_LoadMUS OK: %s\n", fullPath.c_str());
    // }
}

void SimpleAudioEngine::playBackgroundMusic(const char* filePath, bool loop)
{
    // 如果换了文件或还没加载，先加载
    if (g_SimpleAudioEngineEmscripten->musicpath != filePath || !g_SimpleAudioEngineEmscripten->music) {
        preloadBackgroundMusic(filePath);
    }

    if (g_SimpleAudioEngineEmscripten->music) {
        Mix_PlayMusic(g_SimpleAudioEngineEmscripten->music, loop ? -1 : 1);
        Mix_VolumeMusic(static_cast<int>(g_SimpleAudioEngineEmscripten->musicvolume * MIX_MAX_VOLUME));
        g_SimpleAudioEngineEmscripten->musicPlaying = true;
        //printf("[Audio] playBackgroundMusic: %s, loop: %d\n", filePath, loop);
    }
}

void SimpleAudioEngine::stopBackgroundMusic(bool releaseData)
{
    Mix_HaltMusic();
    g_SimpleAudioEngineEmscripten->musicPlaying = false;
    if (releaseData && g_SimpleAudioEngineEmscripten->music) {
        Mix_FreeMusic(g_SimpleAudioEngineEmscripten->music);
        g_SimpleAudioEngineEmscripten->music = nullptr;
    }
}

void SimpleAudioEngine::pauseBackgroundMusic()
{
    Mix_PauseMusic();
}

void SimpleAudioEngine::resumeBackgroundMusic()
{
    Mix_ResumeMusic();
}

void SimpleAudioEngine::rewindBackgroundMusic()
{
    if (g_SimpleAudioEngineEmscripten->music) {
        Mix_PlayMusic(g_SimpleAudioEngineEmscripten->music, -1);
    }
}

bool SimpleAudioEngine::willPlayBackgroundMusic()
{
    return g_SimpleAudioEngineEmscripten->music != nullptr;
}

bool SimpleAudioEngine::isBackgroundMusicPlaying()
{
    return Mix_PlayingMusic() != 0;
}

//
// properties
//

/**
 * The volume of the background music within the range of 0.0 as the minimum and 1.0 as the maximum.
 * @js getMusicVolume
 * @lua getMusicVolume
 */
float SimpleAudioEngine::getBackgroundMusicVolume()
{
    return g_SimpleAudioEngineEmscripten->musicvolume;
}

void SimpleAudioEngine::setBackgroundMusicVolume(float volume)
{
    volume = volume > 1.0f ? 1.0f : volume;
    volume = volume < 0.0f ? 0.0f : volume;
    g_SimpleAudioEngineEmscripten->musicvolume = volume;
    Mix_VolumeMusic(static_cast<int>(volume * MIX_MAX_VOLUME));
}

/**
 * The volume of the effects within the range of 0.0 as the minimum and 1.0 as the maximum.
 */
float SimpleAudioEngine::getEffectsVolume()
{
    return g_SimpleAudioEngineEmscripten->effectsvolume;
}

/**
 * Set the volume of sound effects.
 *
 * @param volume must be within the range of 0.0 as the minimum and 1.0 as the maximum.
 */
void SimpleAudioEngine::setEffectsVolume(float volume)
{
    g_SimpleAudioEngineEmscripten->effectsvolume = volume;
}

/**
 * Play sound effect with a file path, pitch, pan and gain.
 *
 * @param filePath The path of the effect file.
 * @param loop Determines whether to loop the effect playing or not. The default value is false.
 * @param pitch Frequency, normal value is 1.0. Will also change effect play time.
 * @param pan   Stereo effect, in the range of [-1..1] where -1 enables only left channel.
 * @param gain  Volume, in the range of [0..1]. The normal value is 1.
 * @return The sound id.
 *
 * @note Full support is under development, now there are limitations:
 *     - no pitch effect on Samsung Galaxy S2 with OpenSL backend enabled;
 *     - no pitch/pan/gain on win32.
 */
unsigned int SimpleAudioEngine::playEffect(const char* filePath, bool loop, float pitch, float pan, float gain)
{
    return AudioEngine::play2d(filePath, loop, gain);
}

/**
 * Pause playing sound effect.
 *
 * @param soundId The return value of function playEffect.
 */
void SimpleAudioEngine::pauseEffect(unsigned int soundId)
{
    AudioEngine::pause(soundId);
}

/**
 * Pause all playing sound effect.
 */
void SimpleAudioEngine::pauseAllEffects()
{
    AudioEngine::pauseAll();
}

/**
 * Resume playing sound effect.
 *
 * @param soundId The return value of function playEffect.
 */
void SimpleAudioEngine::resumeEffect(unsigned int soundId)
{
    AudioEngine::resume(soundId);
}

/**
 * Resume all playing sound effect.
 */
void SimpleAudioEngine::resumeAllEffects()
{
    AudioEngine::resumeAll();
}

/**
 * Stop playing sound effect.
 *
 * @param soundId The return value of function playEffect.
 */
void SimpleAudioEngine::stopEffect(unsigned int soundId)
{
    AudioEngine::stop(soundId);
}

/**
 * Stop all playing sound effects.
 */
void SimpleAudioEngine::stopAllEffects()
{
    AudioEngine::stopAll();
}

/**
 * Preload a compressed audio file.
 *
 * The compressed audio will be decoded to wave, then written into an internal buffer in SimpleAudioEngine.
 *
 * @param filePath The path of the effect file.
 * @js NA
 */
void SimpleAudioEngine::preloadEffect(const char* filePath)
{
    AudioEngine::preload(filePath);
}

/**
 * Unload the preloaded effect from internal buffer.
 *
 * @param filePath The path of the effect file.
 */
void SimpleAudioEngine::unloadEffect(const char* filePath)
{
    AudioEngine::uncache(filePath);
}
