#pragma once

#include "base/CCRef.h"

#include <functional>
#include <memory>
#include <string>

#define MC_SAFE_DELETE(p)            do { if (p) { delete (p); (p) = 0; } } while (0)
#define MC_SAFE_DELETE_ARRAY(p)      do { if (p) { delete[] ((char*)(p)); (p) = 0; } } while (0)
#define MC_LOG_INFO(format, ...)     do { printf("[MCLOG][INFO] %s:%d " format "\n", __FILE__, __LINE__, ##__VA_ARGS__); } while (0)
#define MC_LOG_DEBUG(format, ...)    do { printf("[MCLOG][DEBUG] %s:%d " format "\n", __FILE__, __LINE__, ##__VA_ARGS__); } while (0)
#define MC_LOG_ERROR(format, ...)    do { printf("[MCLOG][ERROR] %s:%d " format "\n", __FILE__, __LINE__, ##__VA_ARGS__); } while (0)
#define MC_LOG_WARN(format, ...)     do { printf("[MCLOG][WARN] %s:%d " format "\n", __FILE__, __LINE__, ##__VA_ARGS__); } while (0)

#define UR_REQ_BASE                 0
#define UR_SOCKET_CLOSE             (UR_REQ_BASE + 1)
#define UR_SOCKET_ERROR             (UR_REQ_BASE + 2)
#define UR_SOCKET_CONNECT           (UR_REQ_BASE + 3)
#define UR_SOCKET_GRACEFULLY_ERROR  (UR_REQ_BASE + 4)

#define MAX_SESSION_ID 16777216
#define MIN_SESSION_ID 1

namespace cocos2d
{
namespace plugin
{

enum MCError
{
    MCERROR_SUCCESS = 0,
    MCERROR_FAILED,
    MCERROR_GRACEFULLY_ERROR,
    MCERROR_PACKAGE_LARGE,
};

class MCRequect
{
public:
    MCRequect()
        : nMsgType(0), nSessionId(0), nRequest(0), nDataLen(0), pDataPtr(NULL), nMillSecondSpec(0)
    {
    }

    MCRequect(unsigned int nReq, char* pData, int nLen)
        : nMsgType(0), nSessionId(0), nRequest(nReq), nDataLen(nLen), pDataPtr(pData), nMillSecondSpec(0)
    {
    }

    ~MCRequect()
    {
        MC_SAFE_DELETE_ARRAY(pDataPtr);
    }

    int nMsgType;
    int nSessionId;
    int nRequest;
    int nDataLen;
    char* pDataPtr;
    int nMillSecondSpec;
};

class MCClientDelegate
{
public:
    typedef std::function<void(MCClientDelegate*, MCRequect*, void*)> DataReceivedCallback;

    virtual ~MCClientDelegate() {}

    virtual int sendRequest(int requestId, const char* buffer, int len, bool echoWait = true) = 0;
    virtual int reconnection() = 0;
    virtual int disconnect(int flag = 0) = 0;
    virtual int destroy() = 0;
    virtual int destroyAndRelease() = 0;
    virtual int connect() = 0;
    virtual int getClientId() = 0;
    virtual void setCallback(DataReceivedCallback& cb, void* pBind = nullptr) = 0;
};

class MCClientFactory
{
public:
    static MCClientDelegate* createClient(const char* host, const char* port);
};

class MCUdpClientFactory
{
public:
    // Native UDP client. Returns nullptr on Emscripten; Web uses cc.NetClient.
    static MCClientDelegate* createClient(const char* host, const char* port);
};

/**
 * One select pump for all clients.
 *
 * Native builds run select() on a background I/O thread and dispatch events on
 * the game thread from tick(). Emscripten builds run the same select logic
 * inline from tick(), because a browser cannot use raw socket threads.
 */
class MCNetPump
{
public:
    static MCNetPump& instance();

    void start();
    void tick();

    MCClientDelegate* createClient(const char* host, const char* port);
    MCClientDelegate* createUdpClient(const char* host, const char* port);

    // Implementation detail; public only so the internal cpp classes can use it.
    struct Impl;

private:
    MCNetPump();
    ~MCNetPump();

    MCNetPump(const MCNetPump&);
    MCNetPump& operator=(const MCNetPump&);

    std::unique_ptr<Impl> m_Impl;
};

class NetClient : public cocos2d::Ref
{
public:
    static NetClient* create();
    static NetClient* getInstance();
    static void destroyInstance();

    NetClient();
    virtual ~NetClient();

    bool init();
    MCClientDelegate* createClient(const char* host, const char* port);
    void end();
    virtual void update(float t);

    static NetClient* s_Instance;
};

}  // namespace plugin
}  // namespace cocos2d
