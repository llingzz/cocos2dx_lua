/****************************************************************************
 Copyright (c) 2010-2012 cocos2d-x.org
 Copyright (c) 2013-2016 Chukong Technologies Inc.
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

// Emscripten(Web) 平台的 UserDefault 实现：
//   浏览器的虚拟文件系统在页面刷新后不保证持久化，所以这里直接把键值对存进
//   window.localStorage，同步生效，无需 flush。
//   Data 类型统一走 base64 编码后按字符串保存。

#include "base/CCUserDefault.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_EMSCRIPTEN)

#include <cstdlib>
#include <cstring>
#include <string>

#include "base/base64.h"
#include "base/ccUtils.h"
#include "platform/CCPlatformMacros.h"
#include "storage/local-storage/LocalStorage.h"

NS_CC_BEGIN

UserDefault* UserDefault::_userDefault = nullptr;
std::string UserDefault::_filePath = "";
bool UserDefault::_isFilePathInitialized = false;

UserDefault::UserDefault()
{
}

UserDefault::~UserDefault()
{
}

bool UserDefault::getBoolForKey(const char* key)
{
    return getBoolForKey(key, false);
}

bool UserDefault::getBoolForKey(const char* key, bool defaultValue)
{
    std::string value;
    if (localStorageGetItem(key, &value))
    {
        return value == "true";
    }
    return defaultValue;
}

int UserDefault::getIntegerForKey(const char* key)
{
    return getIntegerForKey(key, 0);
}

int UserDefault::getIntegerForKey(const char* key, int defaultValue)
{
    std::string value;
    if (localStorageGetItem(key, &value))
    {
        return atoi(value.c_str());
    }
    return defaultValue;
}

float UserDefault::getFloatForKey(const char* key)
{
    return getFloatForKey(key, 0.0f);
}

float UserDefault::getFloatForKey(const char* key, float defaultValue)
{
    return static_cast<float>(getDoubleForKey(key, static_cast<double>(defaultValue)));
}

double UserDefault::getDoubleForKey(const char* key)
{
    return getDoubleForKey(key, 0.0);
}

double UserDefault::getDoubleForKey(const char* key, double defaultValue)
{
    std::string value;
    if (localStorageGetItem(key, &value))
    {
        return utils::atof(value.c_str());
    }
    return defaultValue;
}

std::string UserDefault::getStringForKey(const char* key)
{
    return getStringForKey(key, "");
}

std::string UserDefault::getStringForKey(const char* key, const std::string& defaultValue)
{
    std::string value;
    if (localStorageGetItem(key, &value))
    {
        return value;
    }
    return defaultValue;
}

Data UserDefault::getDataForKey(const char* key)
{
    return getDataForKey(key, Data());
}

Data UserDefault::getDataForKey(const char* key, const Data& defaultValue)
{
    std::string encodedData;
    if (localStorageGetItem(key, &encodedData) && !encodedData.empty())
    {
        unsigned char* decodedData = nullptr;
        int decodedDataLen = base64Decode(reinterpret_cast<const unsigned char*>(encodedData.c_str()),
                                          static_cast<unsigned int>(encodedData.length()),
                                          &decodedData);
        if (decodedData)
        {
            Data ret;
            ret.fastSet(decodedData, decodedDataLen);
            return ret;
        }
    }
    return defaultValue;
}

void UserDefault::setBoolForKey(const char* key, bool value)
{
    if (!key) return;
    localStorageSetItem(key, value ? "true" : "false");
}

void UserDefault::setIntegerForKey(const char* key, int value)
{
    if (!key) return;
    char buffer[32] = {0};
    snprintf(buffer, sizeof(buffer), "%d", value);
    localStorageSetItem(key, buffer);
}

void UserDefault::setFloatForKey(const char* key, float value)
{
    setDoubleForKey(key, static_cast<double>(value));
}

void UserDefault::setDoubleForKey(const char* key, double value)
{
    if (!key) return;
    char buffer[64] = {0};
    snprintf(buffer, sizeof(buffer), "%.17g", value);
    localStorageSetItem(key, buffer);
}

void UserDefault::setStringForKey(const char* key, const std::string& value)
{
    if (!key) return;
    localStorageSetItem(key, value);
}

void UserDefault::setDataForKey(const char* key, const Data& value)
{
    if (!key) return;
    if (value.isNull() || value.getSize() == 0)
    {
        localStorageSetItem(key, "");
        return;
    }

    char* encodedData = nullptr;
    base64Encode(value.getBytes(), static_cast<unsigned int>(value.getSize()), &encodedData);
    if (encodedData)
    {
        localStorageSetItem(key, encodedData);
        free(encodedData);
    }
}

void UserDefault::flush()
{
    // localStorage 写入即持久化，无需 flush
}

void UserDefault::deleteValueForKey(const char* key)
{
    if (!key) return;
    localStorageRemoveItem(key);
}

UserDefault* UserDefault::getInstance()
{
    if (!_userDefault)
    {
        _userDefault = new UserDefault();
    }
    return _userDefault;
}

void UserDefault::destroyInstance()
{
    delete _userDefault;
    _userDefault = nullptr;
}

void UserDefault::setDelegate(UserDefault* delegate)
{
    if (_userDefault != delegate)
    {
        delete _userDefault;
    }
    _userDefault = delegate;
}

UserDefault* UserDefault::sharedUserDefault()
{
    return UserDefault::getInstance();
}

void UserDefault::purgeSharedUserDefault()
{
    UserDefault::destroyInstance();
}

const std::string& UserDefault::getXMLFilePath()
{
    return _filePath;
}

bool UserDefault::isXMLFileExist()
{
    return false; // Web 端不使用 XML 文件
}

bool UserDefault::createXMLFile()
{
    return true; // Web 端不需要创建 XML 文件
}

void UserDefault::initXMLFilePath()
{
    if (!_isFilePathInitialized)
    {
        _filePath = "/user_default_data";
        _isFilePathInitialized = true;
    }
}

NS_CC_END

#endif // (CC_TARGET_PLATFORM == CC_PLATFORM_EMSCRIPTEN)
