/****************************************************************************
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

// Emscripten(Web) backend of cocos2d::network::WebSocket.
//
// The native implementation in WebSocket.cpp is based on libwebsockets, which is not
// available in the browser. Here the browser WebSocket API is used through
// <emscripten/websocket.h>; the public engine API (init/send/close/Delegate) stays the same,
// so the existing Lua binding (cc.WebSocket) works unchanged on the web.
//
// Remote build note: remember to link with "-lwebsocket.js" (see CMakeLists.txt).

#include "network/WebSocket.h"

#if (CC_TARGET_PLATFORM == CC_PLATFORM_EMSCRIPTEN)

#include <emscripten/websocket.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <mutex>

NS_CC_BEGIN

namespace network {

// Extra state kept for every live browser WebSocket.
struct EmsWebSocketState
{
    WebSocket* owner = nullptr;
    EMSCRIPTEN_WEBSOCKET_T socket = 0;
    bool opened = false;
    // Messages sent before the handshake finished: (payload, isBinary)
    std::vector<std::pair<std::string, bool>> pending;
};

static std::unordered_map<EMSCRIPTEN_WEBSOCKET_T, EmsWebSocketState>* s_emsStates = nullptr;
static std::mutex s_emsStatesMutex;

static std::unordered_map<EMSCRIPTEN_WEBSOCKET_T, EmsWebSocketState>& getEmsStates()
{
    if (!s_emsStates)
    {
        s_emsStates = new std::unordered_map<EMSCRIPTEN_WEBSOCKET_T, EmsWebSocketState>();
    }
    return *s_emsStates;
}

static void flushPendingMessages(EmsWebSocketState& state)
{
    for (auto& msg : state.pending)
    {
        if (msg.second)
        {
            emscripten_websocket_send_binary(state.socket,
                                             const_cast<char*>(msg.first.data()),
                                             static_cast<uint32_t>(msg.first.size()));
        }
        else
        {
            emscripten_websocket_send_utf8_text(state.socket, msg.first.c_str());
        }
    }
    state.pending.clear();
}

// Bridge between the C callbacks of emscripten/websocket.h and WebSocket's private members.
struct WebSocketEmscriptenBridge
{
    static bool onOpen(int /*eventType*/, const EmscriptenWebSocketOpenEvent* event, void* userData);
    static bool onMessage(int /*eventType*/, const EmscriptenWebSocketMessageEvent* event, void* userData);
    static bool onClose(int /*eventType*/, const EmscriptenWebSocketCloseEvent* event, void* userData);
    static bool onError(int /*eventType*/, const EmscriptenWebSocketErrorEvent* event, void* userData);
};

bool WebSocketEmscriptenBridge::onOpen(int, const EmscriptenWebSocketOpenEvent* event, void* /*userData*/)
{
    WebSocket* ws = nullptr;
    {
        std::lock_guard<std::mutex> lock(s_emsStatesMutex);
        auto& states = getEmsStates();
        auto it = states.find(event->socket);
        if (it == states.end())
            return true;
        it->second.opened = true;
        ws = it->second.owner;
        flushPendingMessages(it->second);
    }

    if (ws)
    {
        {
            std::lock_guard<std::mutex> lock(ws->_readyStateMutex);
            ws->_readyState = WebSocket::State::OPEN;
        }
        if (ws->_delegate)
            ws->_delegate->onOpen(ws);
    }
    return true;
}

bool WebSocketEmscriptenBridge::onMessage(int, const EmscriptenWebSocketMessageEvent* event, void* /*userData*/)
{
    WebSocket* ws = nullptr;
    {
        std::lock_guard<std::mutex> lock(s_emsStatesMutex);
        auto& states = getEmsStates();
        auto it = states.find(event->socket);
        if (it == states.end())
            return true;
        ws = it->second.owner;
    }
    if (!ws || !ws->_delegate)
        return true;

    // Keep the payload alive while the delegate runs; the event buffer is only valid inside
    // this callback and the Lua binding may hand the bytes to a Lua string.
    std::vector<char> buffer(event->data, event->data + event->numBytes);

    WebSocket::Data data;
    data.bytes = buffer.empty() ? nullptr : buffer.data();
    data.len = static_cast<ssize_t>(buffer.size());
    data.issued = 0;
    data.isBinary = !event->isText;
    data.ext = nullptr;

    ws->_delegate->onMessage(ws, data);
    return true;
}

bool WebSocketEmscriptenBridge::onClose(int, const EmscriptenWebSocketCloseEvent* event, void* /*userData*/)
{
    WebSocket* ws = nullptr;
    {
        std::lock_guard<std::mutex> lock(s_emsStatesMutex);
        auto& states = getEmsStates();
        auto it = states.find(event->socket);
        if (it == states.end())
            return true;
        ws = it->second.owner;
        states.erase(it);
    }

    // The browser object is no longer needed.
    emscripten_websocket_delete(event->socket);

    if (ws)
    {
        {
            std::lock_guard<std::mutex> lock(ws->_readyStateMutex);
            ws->_readyState = WebSocket::State::CLOSED;
        }
        if (ws->_delegate)
            ws->_delegate->onClose(ws);
    }
    return true;
}

bool WebSocketEmscriptenBridge::onError(int, const EmscriptenWebSocketErrorEvent* /*event*/, void* /*userData*/)
{
    return true;
}

//////////////////////////////////////////////////////////////////////////
// WebSocket implementation (browser backend)
//////////////////////////////////////////////////////////////////////////

void WebSocket::closeAllConnections()
{
    std::vector<EMSCRIPTEN_WEBSOCKET_T> sockets;
    {
        std::lock_guard<std::mutex> lock(s_emsStatesMutex);
        for (auto& item : getEmsStates())
            sockets.push_back(item.first);
    }
    for (auto socket : sockets)
    {
        emscripten_websocket_close(socket, 1000, "normal closure");
    }
}

WebSocket::WebSocket()
: _readyState(State::CLOSED)
, _url("")
, _wsInstance(nullptr)
, _lwsProtocols(nullptr)
, _delegate(nullptr)
, _isDestroyed(std::make_shared<std::atomic<bool>>(false))
, _closeState(CloseState::NONE)
, _resetDirectorListener(nullptr)
{
}

WebSocket::~WebSocket()
{
    std::vector<EMSCRIPTEN_WEBSOCKET_T> toDelete;
    {
        std::lock_guard<std::mutex> lock(s_emsStatesMutex);
        auto& states = getEmsStates();
        for (auto it = states.begin(); it != states.end();)
        {
            if (it->second.owner == this)
            {
                toDelete.push_back(it->first);
                it = states.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
    for (auto socket : toDelete)
    {
        emscripten_websocket_close(socket, 1000, "normal closure");
        emscripten_websocket_delete(socket);
    }
}

bool WebSocket::init(const Delegate& delegate,
                     const std::string& url,
                     const std::vector<std::string>* protocols /* = nullptr */,
                     const std::string& caFilePath /* = "" */)
{
    _delegate = const_cast<Delegate*>(&delegate);
    _url = url;
    _caFilePath = caFilePath;

    {
        std::lock_guard<std::mutex> lock(_readyStateMutex);
        _readyState = State::CONNECTING;
    }

    EmscriptenWebSocketCreateAttributes attr;
    emscripten_websocket_init_create_attributes(&attr);
    attr.url = _url.c_str();

    std::string protocolsStr;
    if (protocols && !protocols->empty())
    {
        for (size_t i = 0; i < protocols->size(); ++i)
        {
            if (i > 0)
                protocolsStr += ",";
            protocolsStr += (*protocols)[i];
        }
        attr.protocols = protocolsStr.c_str();
    }

    EMSCRIPTEN_WEBSOCKET_T socket = emscripten_websocket_new(&attr);
    if (socket <= 0)
    {
        std::lock_guard<std::mutex> lock(_readyStateMutex);
        _readyState = State::CLOSED;
        return false;
    }

    emscripten_websocket_set_onopen_callback(socket, this, WebSocketEmscriptenBridge::onOpen);
    emscripten_websocket_set_onmessage_callback(socket, this, WebSocketEmscriptenBridge::onMessage);
    emscripten_websocket_set_onclose_callback(socket, this, WebSocketEmscriptenBridge::onClose);
    emscripten_websocket_set_onerror_callback(socket, this, WebSocketEmscriptenBridge::onError);

    {
        std::lock_guard<std::mutex> lock(s_emsStatesMutex);
        EmsWebSocketState state;
        state.owner = this;
        state.socket = socket;
        getEmsStates()[socket] = std::move(state);
    }

    return true;
}

void WebSocket::send(const std::string& message)
{
    std::lock_guard<std::mutex> lock(s_emsStatesMutex);
    auto& states = getEmsStates();
    for (auto& item : states)
    {
        if (item.second.owner == this)
        {
            if (!item.second.opened)
            {
                item.second.pending.emplace_back(message, false);
                return;
            }
            emscripten_websocket_send_utf8_text(item.second.socket, message.c_str());
            return;
        }
    }
}

void WebSocket::send(const unsigned char* binaryMsg, unsigned int len)
{
    if (!binaryMsg || len == 0)
        return;

    std::lock_guard<std::mutex> lock(s_emsStatesMutex);
    auto& states = getEmsStates();
    for (auto& item : states)
    {
        if (item.second.owner == this)
        {
            std::string payload(reinterpret_cast<const char*>(binaryMsg), len);
            if (!item.second.opened)
            {
                item.second.pending.emplace_back(payload, true);
                return;
            }
            emscripten_websocket_send_binary(item.second.socket,
                                             const_cast<char*>(payload.data()),
                                             static_cast<uint32_t>(payload.size()));
            return;
        }
    }
}

void WebSocket::close()
{
    closeAsync();
}

void WebSocket::closeAsync()
{
    EMSCRIPTEN_WEBSOCKET_T socket = 0;
    {
        std::lock_guard<std::mutex> lock(s_emsStatesMutex);
        auto& states = getEmsStates();
        for (auto& item : states)
        {
            if (item.second.owner == this)
            {
                socket = item.second.socket;
                break;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(_readyStateMutex);
        if (_readyState != State::CLOSED)
            _readyState = State::CLOSING;
    }

    if (socket > 0)
    {
        emscripten_websocket_close(socket, 1000, "normal closure");
    }
}

WebSocket::State WebSocket::getReadyState()
{
    std::lock_guard<std::mutex> lock(_readyStateMutex);
    return _readyState;
}

} // namespace network

NS_CC_END

#endif // (CC_TARGET_PLATFORM == CC_PLATFORM_EMSCRIPTEN)
