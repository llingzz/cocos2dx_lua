#include "pch.h"
#include "netplugin.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

#if !defined(__EMSCRIPTEN__)
#include <condition_variable>
#include <thread>
#endif

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
typedef int socklen_t;
typedef SOCKET MCSOCKET;
#define MC_INVALID_SOCKET INVALID_SOCKET
#define MC_SOCKET_ERROR SOCKET_ERROR
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
typedef int MCSOCKET;
#define MC_INVALID_SOCKET (-1)
#define MC_SOCKET_ERROR (-1)
#endif

namespace cocos2d
{
namespace plugin
{


const int kMaxFrameSize = 16 * 1024 * 1024;
const int kConnectTimeoutMs = 10000;

uint64_t gettime_usec()
{
#if defined(_WIN32)
    LARGE_INTEGER freq;
    LARGE_INTEGER counter;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    return static_cast<uint64_t>(counter.QuadPart * 1000000ULL / freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000ULL + ts.tv_nsec / 1000ULL;
#endif
}

int socketError()
{
#if defined(_WIN32)
    return WSAGetLastError();
#else
    return errno;
#endif
}

bool isWouldBlock(int error)
{
#if defined(_WIN32)
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
#else
    return error == EWOULDBLOCK || error == EINPROGRESS || error == EAGAIN;
#endif
}

bool isConnectInProgress(int error)
{
#if defined(_WIN32)
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
#else
    return error == EINPROGRESS || error == EWOULDBLOCK;
#endif
}


class MCSocket
{
public:
    static int startUp()
    {
#if defined(_WIN32)
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data);
#else
        return 0;
#endif
    }

    static int cleanUp()
    {
#if defined(_WIN32)
        return WSACleanup();
#else
        return 0;
#endif
    }

    static MCSocket* createWithNoBlock(int family, int socktype, int protocol)
    {
        MCSocket* socket = new MCSocket();
        if (socket != nullptr && socket->initWithNoBlock(family, socktype, protocol))
        {
            return socket;
        }
        delete socket;
        return nullptr;
    }

    ~MCSocket()
    {
        close();
    }

    MCSOCKET socket() const { return m_Socket; }

    int connect(const struct sockaddr* name, int namelen)
    {
        return ::connect(m_Socket, name, namelen);
    }

    int send(const char* buf, int len, int flags = 0)
    {
        return static_cast<int>(::send(m_Socket, buf, len, flags));
    }

    int recv(char* buf, int len, int flags = 0)
    {
        return static_cast<int>(::recv(m_Socket, buf, len, flags));
    }

    int close()
    {
        if (m_Socket == MC_INVALID_SOCKET)
        {
            return 0;
        }
#if defined(_WIN32)
        int result = ::closesocket(m_Socket);
#else
        int result = ::close(m_Socket);
#endif
        m_Socket = MC_INVALID_SOCKET;
        return result;
    }

    int getError() const { return socketError(); }

    static int select(int nfds, fd_set* readfds, fd_set* writefds, fd_set* exceptfds,
        const struct timeval* timeout)
    {
#if defined(_WIN32)
        return ::select(nfds, readfds, writefds, exceptfds, timeout);
#else
        return ::select(nfds, readfds, writefds, exceptfds, const_cast<struct timeval*>(timeout));
#endif
    }

    static int getaddrinfo(const char* node, const char* service,
        const struct addrinfo* hints, struct addrinfo** res)
    {
        return ::getaddrinfo(node, service, hints, res);
    }

    static void freeaddrinfo(struct addrinfo* ai)
    {
        ::freeaddrinfo(ai);
    }

    static int getsockopt(int sockfd, int level, int optname, void* optval, socklen_t* optlen)
    {
        return ::getsockopt(sockfd, level, optname, static_cast<char*>(optval), optlen);
    }

    static bool is_ipv4(const char* ip)
    {
        struct in_addr addr;
        return inet_pton(AF_INET, ip, &addr) == 1;
    }

    static bool is_ipv6(const char* ip)
    {
        struct in6_addr addr;
        return inet_pton(AF_INET6, ip, &addr) == 1;
    }

private:
    explicit MCSocket(MCSOCKET socket = MC_INVALID_SOCKET) : m_Socket(socket) {}

    bool initWithNoBlock(int family, int socktype, int protocol)
    {
        m_Socket = ::socket(family, socktype, protocol);
        if (m_Socket == MC_INVALID_SOCKET)
        {
            return false;
        }

#if defined(_WIN32)
        u_long mode = 1;
        if (ioctlsocket(m_Socket, FIONBIO, &mode) != 0)
        {
            close();
            return false;
        }
#else
        int flags = fcntl(m_Socket, F_GETFL, 0);
        if (flags < 0 || fcntl(m_Socket, F_SETFL, flags | O_NONBLOCK) < 0)
        {
            close();
            return false;
        }
#if defined(__APPLE__)
        int set = 1;
        setsockopt(m_Socket, SOL_SOCKET, SO_NOSIGPIPE, &set, sizeof(set));
#endif
#endif
        return true;
    }

    MCSOCKET m_Socket;
};

class MCBuffer
{
public:
    MCBuffer() : m_ReadIndex(0) {}
    ~MCBuffer() {}

    const char* peek() const
    {
        return m_ReadIndex < m_Data.size() ? m_Data.data() + m_ReadIndex : nullptr;
    }

    size_t readableBytes() const
    {
        return m_Data.size() - m_ReadIndex;
    }

    void retrieve(size_t len)
    {
        m_ReadIndex += (len < readableBytes() ? len : readableBytes());
        if (m_ReadIndex == m_Data.size())
        {
            clear();
        }
    }

    void append(const char* data, size_t len)
    {
        if (data != nullptr && len > 0)
        {
            m_Data.insert(m_Data.end(), data, data + len);
        }
    }

    void clear()
    {
        m_Data.clear();
        m_ReadIndex = 0;
    }

    bool empty() const { return readableBytes() == 0; }

private:
    MCBuffer(const MCBuffer&);
    MCBuffer& operator=(const MCBuffer&);

    std::vector<char> m_Data;
    size_t m_ReadIndex;
};

class MCCodec
{
public:
    MCCodec() {}
    ~MCCodec() {}

    int encode(const char* data, int len, std::vector<char>& out)
    {
        if (len < 0 || len > kMaxFrameSize)
        {
            return MCERROR_PACKAGE_LARGE;
        }

        out.resize(static_cast<size_t>(len) + 4);
        const uint32_t bodyLen = static_cast<uint32_t>(len);
        out[0] = static_cast<char>(bodyLen & 0xff);
        out[1] = static_cast<char>((bodyLen >> 8) & 0xff);
        out[2] = static_cast<char>((bodyLen >> 16) & 0xff);
        out[3] = static_cast<char>((bodyLen >> 24) & 0xff);
        if (len > 0)
        {
            memcpy(out.data() + 4, data, static_cast<size_t>(len));
        }
        return MCERROR_SUCCESS;
    }

    int decode(const char* data, int len, const std::function<void(const char*, int)>& onFrame)
    {
        if (data == nullptr || len <= 0)
        {
            return MCERROR_SUCCESS;
        }

        m_ReceiveBuffer.append(data, static_cast<size_t>(len));

        while (m_ReceiveBuffer.readableBytes() >= 4)
        {
            const unsigned char* head = reinterpret_cast<const unsigned char*>(m_ReceiveBuffer.peek());
            const uint32_t bodyLen = static_cast<uint32_t>(head[0])
                | (static_cast<uint32_t>(head[1]) << 8)
                | (static_cast<uint32_t>(head[2]) << 16)
                | (static_cast<uint32_t>(head[3]) << 24);

            if (bodyLen > static_cast<uint32_t>(kMaxFrameSize))
            {
                MC_LOG_ERROR("MCCodec: frame too large(%u)", bodyLen);
                m_ReceiveBuffer.clear();
                return MCERROR_PACKAGE_LARGE;
            }

            if (m_ReceiveBuffer.readableBytes() < static_cast<size_t>(bodyLen) + 4)
            {
                break;
            }

            const char* body = m_ReceiveBuffer.peek() + 4;
            onFrame(body, static_cast<int>(bodyLen));
            m_ReceiveBuffer.retrieve(static_cast<size_t>(bodyLen) + 4);
        }

        return MCERROR_SUCCESS;
    }

    void clear()
    {
        m_ReceiveBuffer.clear();
    }

private:
    MCBuffer m_ReceiveBuffer;
};

class MCChannel
{
public:
    enum class State
    {
        Connecting,
        Connected,
        Closed,
    };

    MCChannel(int id, const std::string& host, const std::string& port)
        : m_Id(id), m_Host(host), m_Port(port), m_Socket(nullptr), m_State(State::Closed),
          m_ConnectStart(0), m_LastError(0)
    {
    }

    ~MCChannel()
    {
        close();
    }

    int id() const { return m_Id; }
    State state() const { return m_State; }
    bool isOpen() const { return m_State != State::Closed; }
    int lastError() const { return m_LastError; }
    int fd() const { return m_Socket != nullptr ? static_cast<int>(m_Socket->socket()) : -1; }
    bool hasPendingSend() const { return !m_SendQueue.empty(); }
    int socketErrorCode() const { return getError(); }

    bool open()
    {
        struct addrinfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        struct addrinfo* result = nullptr;
        const int rc = MCSocket::getaddrinfo(m_Host.c_str(), m_Port.c_str(), &hints, &result);
        if (rc != 0 || result == nullptr)
        {
            m_LastError = rc;
            return false;
        }

        for (struct addrinfo* it = result; it != nullptr; it = it->ai_next)
        {
            MCSocket* socket = MCSocket::createWithNoBlock(it->ai_family, it->ai_socktype, it->ai_protocol);
            if (socket == nullptr)
            {
                continue;
            }

            const int r = socket->connect(it->ai_addr, static_cast<int>(it->ai_addrlen));
            if (r == 0)
            {
                m_Socket = socket;
                m_State = State::Connected;
                m_ConnectStart = gettime_usec();
                MCSocket::freeaddrinfo(result);
                return true;
            }

            const int error = socket->getError();
            if (r == MC_SOCKET_ERROR && isConnectInProgress(error))
            {
                m_Socket = socket;
                m_State = State::Connecting;
                m_ConnectStart = gettime_usec();
                m_LastError = 0;
                MCSocket::freeaddrinfo(result);
                return true;
            }

            delete socket;
        }

        MCSocket::freeaddrinfo(result);
        return false;
    }

    int checkConnected()
    {
        if (m_Socket == nullptr)
        {
            return -1;
        }

        int error = 0;
        socklen_t length = sizeof(error);
        if (MCSocket::getsockopt(fd(), SOL_SOCKET, SO_ERROR, &error, &length) != 0)
        {
            m_LastError = getError();
            return -1;
        }

        if (error != 0)
        {
            m_LastError = error;
            return -1;
        }

        m_State = State::Connected;
        return 0;
    }

    void enqueue(const char* data, size_t length)
    {
        if (data != nullptr && length > 0)
        {
            m_SendQueue.push_back(std::vector<char>(data, data + length));
        }
    }

    int flush()
    {
        while (!m_SendQueue.empty())
        {
            std::vector<char>& front = m_SendQueue.front();
            const int n = m_Socket->send(front.data(), static_cast<int>(front.size()));
            if (n > 0)
            {
                if (static_cast<size_t>(n) == front.size())
                {
                    m_SendQueue.pop_front();
                }
                else
                {
                    front.erase(front.begin(), front.begin() + n);
                }
                continue;
            }

            if (n < 0 && isWouldBlock(m_Socket->getError()))
            {
                return 0;
            }

            m_LastError = n < 0 ? m_Socket->getError() : 0;
            return -1;
        }
        return 0;
    }

    int recv(char* buffer, int length)
    {
        if (m_Socket == nullptr)
        {
            return -1;
        }
        return m_Socket->recv(buffer, length);
    }

    bool timedOut(uint64_t now) const
    {
        return m_State == State::Connecting
            && m_ConnectStart != 0
            && now > m_ConnectStart + static_cast<uint64_t>(kConnectTimeoutMs) * 1000ULL;
    }

    void close()
    {
        if (m_Socket != nullptr)
        {
            delete m_Socket;
            m_Socket = nullptr;
        }
        m_SendQueue.clear();
        m_State = State::Closed;
    }

private:
    int getError() const
    {
        return m_Socket != nullptr ? m_Socket->getError() : 0;
    }

    int m_Id;
    std::string m_Host;
    std::string m_Port;
    MCSocket* m_Socket;
    State m_State;
    std::deque<std::vector<char>> m_SendQueue;
    uint64_t m_ConnectStart;
    int m_LastError;
};

class MCUdpChannel
{
public:
    MCUdpChannel(int id, const std::string& host, const std::string& port)
        : m_Id(id), m_Host(host), m_Port(port), m_Socket(nullptr), m_Open(false), m_LastError(0)
    {
    }

    ~MCUdpChannel()
    {
        close();
    }

    int id() const { return m_Id; }
    bool isOpen() const { return m_Open; }
    int fd() const { return m_Socket != nullptr ? static_cast<int>(m_Socket->socket()) : -1; }
    int lastError() const { return m_LastError; }

    bool open()
    {
        struct addrinfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_protocol = IPPROTO_UDP;

        struct addrinfo* result = nullptr;
        const int rc = MCSocket::getaddrinfo(m_Host.c_str(), m_Port.c_str(), &hints, &result);
        if (rc != 0 || result == nullptr)
        {
            m_LastError = rc;
            return false;
        }

        for (struct addrinfo* it = result; it != nullptr; it = it->ai_next)
        {
            MCSocket* socket = MCSocket::createWithNoBlock(it->ai_family, it->ai_socktype, it->ai_protocol);
            if (socket == nullptr)
            {
                continue;
            }

            const int r = socket->connect(it->ai_addr, static_cast<int>(it->ai_addrlen));
            const int error = socket->getError();
            if (r == 0 || (r == MC_SOCKET_ERROR && isWouldBlock(error)))
            {
                m_Socket = socket;
                m_Open = true;
                MCSocket::freeaddrinfo(result);
                return true;
            }

            m_LastError = error;
            delete socket;
        }

        MCSocket::freeaddrinfo(result);
        return false;
    }

    int send(const char* data, int length)
    {
        if (m_Socket == nullptr)
        {
            return -1;
        }
        return m_Socket->send(data, length);
    }

    int recv(char* buffer, int length)
    {
        if (m_Socket == nullptr)
        {
            return -1;
        }
        return m_Socket->recv(buffer, length);
    }

    void close()
    {
        if (m_Socket != nullptr)
        {
            delete m_Socket;
            m_Socket = nullptr;
        }
        m_Open = false;
    }

private:
    int m_Id;
    std::string m_Host;
    std::string m_Port;
    MCSocket* m_Socket;
    bool m_Open;
    int m_LastError;
};
struct NetCommand
{
    enum class Type
    {
        Open,
        Send,
        Close,
    };

    NetCommand() : type(Type::Open), udp(false), clientId(0) {}

    Type type;
    bool udp;
    int clientId;
    std::string host;
    std::string port;
    std::vector<char> data;
};

struct NetEvent
{
    enum class Type
    {
        Connected,
        Data,
        Error,
    };

    NetEvent() : type(Type::Connected), udp(false), clientId(0), error(0) {}

    Type type;
    bool udp;
    int clientId;
    int error;
    std::vector<char> data;
};

class MCClientImpl;
class MCUdpClientImpl;

struct MCNetPump::Impl
{
    std::map<int, std::unique_ptr<MCChannel>> channels;
    std::map<int, MCClientImpl*> clients;
    std::map<int, std::unique_ptr<MCUdpChannel>> udpChannels;
    std::map<int, MCUdpClientImpl*> udpClients;
    int nextId;
    std::mutex mutex;
    std::deque<NetCommand> commands;
    std::deque<NetEvent> events;

#if !defined(__EMSCRIPTEN__)
    std::thread thread;
    std::condition_variable condition;
    std::atomic<bool> running;
#endif

    Impl() : nextId(0)
#if !defined(__EMSCRIPTEN__)
        , running(false)
#endif
    {
    }

    ~Impl()
    {
#if !defined(__EMSCRIPTEN__)
        stopThread();
#endif
    }

    void startThread();
    void stopThread();
    void submit(NetCommand command);
    void postEvent(NetEvent event);
    void processCommands();
    void selectOnce();
    void checkTimeouts();
    void pumpOnce();
    void ioLoop();
    void dispatchEvents();
    void tick();
    void reapClients();

#if !defined(__EMSCRIPTEN__)
    std::deque<NetCommand> takeCommands()
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::deque<NetCommand> result;
        result.swap(commands);
        return result;
    }

    std::deque<NetEvent> takeEvents()
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::deque<NetEvent> result;
        result.swap(events);
        return result;
    }
#else
    std::deque<NetCommand> takeCommands()
    {
        std::deque<NetCommand> result;
        result.swap(commands);
        return result;
    }

    std::deque<NetEvent> takeEvents()
    {
        std::deque<NetEvent> result;
        result.swap(events);
        return result;
    }
#endif
};

class MCClientImpl : public MCClientDelegate
{
public:
    MCClientImpl(MCNetPump::Impl* pump, int id, const std::string& host, const std::string& port)
        : m_Pump(pump), m_Id(id), m_Host(host), m_Port(port), m_State(State::Idle),
          m_CurrentSession(0), m_DeleteRequested(false)
    {
    }

    virtual ~MCClientImpl() {}

    int connect() override
    {
        if (m_State == State::Connecting || m_State == State::Connected)
        {
            return 0;
        }

        m_State = State::Connecting;

        NetCommand command;
        command.type = NetCommand::Type::Open;
        command.clientId = m_Id;
        command.host = m_Host;
        command.port = m_Port;
        m_Pump->submit(command);
        return 0;
    }

    int sendRequest(int requestId, const char* buffer, int len, bool echoWait = true) override
    {
        (void)requestId;
        (void)echoWait;

        if (m_State != State::Connected)
        {
            return -1;
        }

        std::vector<char> frame;
        if (m_Codec.encode(buffer, len, frame) != MCERROR_SUCCESS)
        {
            return -1;
        }

        NetCommand command;
        command.type = NetCommand::Type::Send;
        command.clientId = m_Id;
        command.data.swap(frame);
        m_Pump->submit(command);

        ++m_CurrentSession;
        if (m_CurrentSession > MAX_SESSION_ID)
        {
            m_CurrentSession = MIN_SESSION_ID;
        }
        return m_CurrentSession;
    }

    int reconnection() override
    {
        NetCommand command;
        command.type = NetCommand::Type::Close;
        command.clientId = m_Id;
        m_Pump->submit(command);
        m_State = State::Idle;
        return connect();
    }

    int disconnect(int flag = 0) override
    {
        (void)flag;
        NetCommand command;
        command.type = NetCommand::Type::Close;
        command.clientId = m_Id;
        m_Pump->submit(command);
        m_State = State::Closed;
        m_Codec.clear();
        return 0;
    }

    int destroy() override
    {
        disconnect(0);
        m_DeleteRequested = true;
        return 0;
    }

    int destroyAndRelease() override
    {
        return destroy();
    }

    int getClientId() override
    {
        return m_Id;
    }

    void setCallback(DataReceivedCallback& cb, void* bind = nullptr) override
    {
        m_Callback = std::bind(cb, std::placeholders::_1, std::placeholders::_2, bind);
    }

    void onEvent(const NetEvent& event)
    {
        if (m_DeleteRequested)
        {
            return;
        }

        if (event.type == NetEvent::Type::Connected)
        {
            if (m_State == State::Closed)
            {
                return;
            }
            m_State = State::Connected;
            deliver(UR_SOCKET_CONNECT, nullptr, 0, 0);
            return;
        }

        if (event.type == NetEvent::Type::Data)
        {
            if (m_State != State::Connected)
            {
                return;
            }

            MCClientImpl* self = this;
            m_Codec.decode(event.data.data(), static_cast<int>(event.data.size()),
                [self](const char* body, int length) {
                    self->deliver(0, body, length, 0);
                });
            return;
        }

        if (event.type == NetEvent::Type::Error)
        {
            m_State = State::Closed;
            deliver(event.error == MCERROR_GRACEFULLY_ERROR ? UR_SOCKET_GRACEFULLY_ERROR : UR_SOCKET_ERROR,
                nullptr, 0, event.error);
        }
    }


    bool deleteRequested() const { return m_DeleteRequested; }

private:
    enum class State
    {
        Idle,
        Connecting,
        Connected,
        Closed,
    };

    void deliver(int request, const char* data, int length, int error)
    {
        if (!m_Callback)
        {
            return;
        }

        MCRequect requect;
        requect.nRequest = request;
        requect.nSessionId = 0;
        requect.nMsgType = 0;
        requect.nMillSecondSpec = 0;
        if (data != nullptr && length > 0)
        {
            requect.pDataPtr = new char[static_cast<size_t>(length) + 1];
            memcpy(requect.pDataPtr, data, static_cast<size_t>(length));
            requect.pDataPtr[length] = '\0';
            requect.nDataLen = length;
        }
        if (error != 0)
        {
            requect.nMsgType = error;
        }
        m_Callback(this, &requect);
    }

    MCNetPump::Impl* m_Pump;
    int m_Id;
    std::string m_Host;
    std::string m_Port;
    State m_State;
    MCCodec m_Codec;
    std::function<void(MCClientDelegate*, MCRequect*)> m_Callback;
    int m_CurrentSession;
    bool m_DeleteRequested;
};

class MCUdpClientImpl : public MCClientDelegate
{
public:
    MCUdpClientImpl(MCNetPump::Impl* pump, int id, const std::string& host, const std::string& port)
        : m_Pump(pump), m_Id(id), m_Host(host), m_Port(port), m_State(State::Idle), m_DeleteRequested(false)
    {
    }

    virtual ~MCUdpClientImpl() {}

    int connect() override
    {
        if (m_State == State::Connecting || m_State == State::Connected)
        {
            return 0;
        }

        m_State = State::Connecting;
        NetCommand command;
        command.udp = true;
        command.type = NetCommand::Type::Open;
        command.clientId = m_Id;
        command.host = m_Host;
        command.port = m_Port;
        m_Pump->submit(command);
        return 0;
    }

    int sendRequest(int requestId, const char* buffer, int len, bool echoWait = true) override
    {
        (void)requestId;
        (void)echoWait;

        if (m_State != State::Connected || buffer == nullptr || len <= 0)
        {
            return -1;
        }

        NetCommand command;
        command.udp = true;
        command.type = NetCommand::Type::Send;
        command.clientId = m_Id;
        command.data.assign(buffer, buffer + len);
        m_Pump->submit(command);
        return 1;
    }

    int reconnection() override
    {
        disconnect();
        return connect();
    }

    int disconnect(int flag = 0) override
    {
        (void)flag;
        NetCommand command;
        command.udp = true;
        command.type = NetCommand::Type::Close;
        command.clientId = m_Id;
        m_Pump->submit(command);
        m_State = State::Closed;
        return 0;
    }

    int destroy() override
    {
        disconnect(0);
        m_DeleteRequested = true;
        return 0;
    }

    int destroyAndRelease() override
    {
        return destroy();
    }

    int getClientId() override
    {
        return m_Id;
    }

    void setCallback(DataReceivedCallback& cb, void* bind = nullptr) override
    {
        m_Callback = std::bind(cb, std::placeholders::_1, std::placeholders::_2, bind);
    }

    void onEvent(const NetEvent& event)
    {
        if (m_DeleteRequested)
        {
            return;
        }

        if (event.type == NetEvent::Type::Connected)
        {
            if (m_State == State::Closed)
            {
                return;
            }
            m_State = State::Connected;
            deliver(UR_SOCKET_CONNECT, nullptr, 0, 0);
            return;
        }

        if (event.type == NetEvent::Type::Data)
        {
            if (m_State != State::Connected)
            {
                return;
            }
            deliver(0, event.data.data(), static_cast<int>(event.data.size()), 0);
            return;
        }

        if (event.type == NetEvent::Type::Error)
        {
            m_State = State::Closed;
            deliver(event.error == MCERROR_GRACEFULLY_ERROR ? UR_SOCKET_GRACEFULLY_ERROR : UR_SOCKET_ERROR,
                nullptr, 0, event.error);
        }
    }

    bool deleteRequested() const { return m_DeleteRequested; }

private:
    enum class State
    {
        Idle,
        Connecting,
        Connected,
        Closed,
    };

    void deliver(int request, const char* data, int length, int error)
    {
        if (!m_Callback)
        {
            return;
        }

        MCRequect requect;
        requect.nRequest = request;
        requect.nSessionId = 0;
        requect.nMsgType = 0;
        requect.nMillSecondSpec = 0;
        if (data != nullptr && length > 0)
        {
            requect.pDataPtr = new char[static_cast<size_t>(length) + 1];
            memcpy(requect.pDataPtr, data, static_cast<size_t>(length));
            requect.pDataPtr[length] = '\0';
            requect.nDataLen = length;
        }
        if (error != 0)
        {
            requect.nMsgType = error;
        }
        m_Callback(this, &requect);
    }

    MCNetPump::Impl* m_Pump;
    int m_Id;
    std::string m_Host;
    std::string m_Port;
    State m_State;
    std::function<void(MCClientDelegate*, MCRequect*)> m_Callback;
    bool m_DeleteRequested;
};
void MCNetPump::Impl::startThread()
{
#if !defined(__EMSCRIPTEN__)
    if (running)
    {
        return;
    }
    running = true;
    thread = std::thread([this]() { ioLoop(); });
#endif
}

void MCNetPump::Impl::stopThread()
{
#if !defined(__EMSCRIPTEN__)
    if (!running)
    {
        return;
    }
    running = false;
    condition.notify_all();
    if (thread.joinable())
    {
        thread.join();
    }
#endif
}

void MCNetPump::Impl::submit(NetCommand command)
{
#if !defined(__EMSCRIPTEN__)
    {
        std::lock_guard<std::mutex> lock(mutex);
        commands.push_back(std::move(command));
    }
    condition.notify_one();
#else
    commands.push_back(std::move(command));
#endif
}

void MCNetPump::Impl::postEvent(NetEvent event)
{
#if !defined(__EMSCRIPTEN__)
    std::lock_guard<std::mutex> lock(mutex);
#endif
    events.push_back(std::move(event));
}

void MCNetPump::Impl::processCommands()
{
    std::deque<NetCommand> pending = takeCommands();
    for (NetCommand& command : pending)
    {
        if (command.udp)
        {
            if (command.type == NetCommand::Type::Open)
            {
                std::unique_ptr<MCUdpChannel> channel(new MCUdpChannel(command.clientId, command.host, command.port));
                if (!channel->open())
                {
                    NetEvent event;
                    event.udp = true;
                    event.type = NetEvent::Type::Error;
                    event.clientId = command.clientId;
                    event.error = MCERROR_FAILED;
                    postEvent(std::move(event));
                    continue;
                }

                udpChannels[command.clientId] = std::move(channel);
                NetEvent event;
                event.udp = true;
                event.type = NetEvent::Type::Connected;
                event.clientId = command.clientId;
                event.error = 0;
                postEvent(std::move(event));
                continue;
            }

            std::map<int, std::unique_ptr<MCUdpChannel>>::iterator udpIt =
                udpChannels.find(command.clientId);
            if (udpIt == udpChannels.end())
            {
                continue;
            }

            if (command.type == NetCommand::Type::Send)
            {
                if (udpIt->second->send(command.data.data(), static_cast<int>(command.data.size())) < 0)
                {
                    NetEvent event;
                    event.udp = true;
                    event.type = NetEvent::Type::Error;
                    event.clientId = command.clientId;
                    event.error = MCERROR_FAILED;
                    postEvent(std::move(event));
                    udpIt->second->close();
                    udpChannels.erase(udpIt);
                }
            }
            else if (command.type == NetCommand::Type::Close)
            {
                udpIt->second->close();
                udpChannels.erase(udpIt);
            }
            continue;
        }

        if (command.type == NetCommand::Type::Open)
        {
            std::unique_ptr<MCChannel> channel(new MCChannel(command.clientId, command.host, command.port));
            if (!channel->open())
            {
                NetEvent event;
                event.type = NetEvent::Type::Error;
                event.clientId = command.clientId;
                event.error = MCERROR_FAILED;
                postEvent(std::move(event));
                continue;
            }

            const bool connected = channel->state() == MCChannel::State::Connected;
            channels[command.clientId] = std::move(channel);
            if (connected)
            {
                NetEvent event;
                event.type = NetEvent::Type::Connected;
                event.clientId = command.clientId;
                event.error = 0;
                postEvent(std::move(event));
            }
            continue;
        }

        std::map<int, std::unique_ptr<MCChannel>>::iterator it = channels.find(command.clientId);
        if (it == channels.end())
        {
            continue;
        }

        if (command.type == NetCommand::Type::Send)
        {
            if (!command.data.empty())
            {
                it->second->enqueue(command.data.data(), command.data.size());
            }
        }
        else if (command.type == NetCommand::Type::Close)
        {
            it->second->close();
            channels.erase(it);
        }
    }
}

void MCNetPump::Impl::selectOnce()
{
    if (channels.empty() && udpChannels.empty())
    {
        return;
    }

    fd_set readfds;
    fd_set writefds;
    fd_set exceptfds;
    FD_ZERO(&readfds);
    FD_ZERO(&writefds);
    FD_ZERO(&exceptfds);

    int maxFd = -1;
    for (std::map<int, std::unique_ptr<MCChannel>>::iterator it = channels.begin();
         it != channels.end(); ++it)
    {
        MCChannel* channel = it->second.get();
        if (!channel->isOpen())
        {
            continue;
        }

        const int fd = channel->fd();
        if (fd < 0)
        {
            continue;
        }

        maxFd = (fd > maxFd ? fd : maxFd);
        if (channel->state() == MCChannel::State::Connecting)
        {
            FD_SET(fd, &writefds);
            FD_SET(fd, &exceptfds);
        }
        else if (channel->state() == MCChannel::State::Connected)
        {
            FD_SET(fd, &readfds);
            FD_SET(fd, &exceptfds);
            if (channel->hasPendingSend())
            {
                FD_SET(fd, &writefds);
            }
        }
    }

    for (std::map<int, std::unique_ptr<MCUdpChannel>>::iterator it = udpChannels.begin();
         it != udpChannels.end(); ++it)
    {
        MCUdpChannel* channel = it->second.get();
        if (!channel->isOpen())
        {
            continue;
        }

        const int fd = channel->fd();
        if (fd < 0)
        {
            continue;
        }

        maxFd = (fd > maxFd ? fd : maxFd);
        FD_SET(fd, &readfds);
        FD_SET(fd, &exceptfds);
    }

    if (maxFd < 0)
    {
        return;
    }

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    const int ready = MCSocket::select(maxFd + 1, &readfds, &writefds, &exceptfds, &tv);
    if (ready <= 0)
    {
        return;
    }

    std::vector<int> channelIds;
    for (std::map<int, std::unique_ptr<MCChannel>>::iterator it = channels.begin();
         it != channels.end(); ++it)
    {
        channelIds.push_back(it->first);
    }

    for (int channelId : channelIds)
    {
        std::map<int, std::unique_ptr<MCChannel>>::iterator it = channels.find(channelId);
        if (it == channels.end())
        {
            continue;
        }

        MCChannel* channel = it->second.get();
        if (!channel->isOpen())
        {
            continue;
        }

        const int fd = channel->fd();
        bool failed = false;
        int error = 0;

        if (FD_ISSET(fd, &writefds))
        {
            if (channel->state() == MCChannel::State::Connecting)
            {
                if (channel->checkConnected() != 0)
                {
                    failed = true;
                    error = channel->lastError();
                }
                else
                {
                    NetEvent event;
                    event.type = NetEvent::Type::Connected;
                    event.clientId = channel->id();
                    event.error = 0;
                    postEvent(std::move(event));
                }
            }

            if (!failed && channel->state() == MCChannel::State::Connected)
            {
                if (channel->flush() != 0)
                {
                    failed = true;
                    error = channel->lastError();
                }
            }
        }

        if (!failed && FD_ISSET(fd, &readfds))
        {
            char buffer[8192];
            for (;;)
            {
                const int n = channel->recv(buffer, sizeof(buffer));
                if (n > 0)
                {
                    NetEvent event;
                    event.type = NetEvent::Type::Data;
                    event.clientId = channel->id();
                    event.error = 0;
                    event.data.assign(buffer, buffer + n);
                    postEvent(std::move(event));
                    continue;
                }

                if (n == 0)
                {
                    failed = true;
                    error = MCERROR_GRACEFULLY_ERROR;
                }
                else if (!isWouldBlock(channel->socketErrorCode()))
                {
                    failed = true;
                    error = channel->lastError();
                }
                break;
            }
        }

        if (!failed && FD_ISSET(fd, &exceptfds))
        {
            failed = true;
            error = channel->lastError();
        }

        if (failed)
        {
            channel->close();
            NetEvent event;
            event.type = NetEvent::Type::Error;
            event.clientId = channel->id();
            event.error = error != 0 ? error : MCERROR_FAILED;
            postEvent(std::move(event));
            channels.erase(channelId);
        }
    }

    std::vector<int> udpChannelIds;
    for (std::map<int, std::unique_ptr<MCUdpChannel>>::iterator it = udpChannels.begin();
         it != udpChannels.end(); ++it)
    {
        udpChannelIds.push_back(it->first);
    }

    for (int channelId : udpChannelIds)
    {
        std::map<int, std::unique_ptr<MCUdpChannel>>::iterator it = udpChannels.find(channelId);
        if (it == udpChannels.end())
        {
            continue;
        }

        MCUdpChannel* channel = it->second.get();
        if (!channel->isOpen())
        {
            continue;
        }

        const int fd = channel->fd();
        bool failed = false;
        int error = 0;

        if (FD_ISSET(fd, &readfds))
        {
            char buffer[65536];
            for (;;)
            {
                const int n = channel->recv(buffer, sizeof(buffer));
                if (n > 0)
                {
                    NetEvent event;
                    event.udp = true;
                    event.type = NetEvent::Type::Data;
                    event.clientId = channel->id();
                    event.error = 0;
                    event.data.assign(buffer, buffer + n);
                    postEvent(std::move(event));
                    continue;
                }

                if (n < 0 && !isWouldBlock(socketError()))
                {
                    failed = true;
                    error = MCERROR_FAILED;
                }
                break;
            }
        }

        if (!failed && FD_ISSET(fd, &exceptfds))
        {
            failed = true;
            error = MCERROR_FAILED;
        }

        if (failed)
        {
            channel->close();
            NetEvent event;
            event.udp = true;
            event.type = NetEvent::Type::Error;
            event.clientId = channel->id();
            event.error = error != 0 ? error : MCERROR_FAILED;
            postEvent(std::move(event));
            udpChannels.erase(channelId);
        }
    }
}

void MCNetPump::Impl::checkTimeouts()
{
    const uint64_t now = gettime_usec();
    std::vector<int> expired;
    for (std::map<int, std::unique_ptr<MCChannel>>::iterator it = channels.begin();
         it != channels.end(); ++it)
    {
        if (it->second->timedOut(now))
        {
            expired.push_back(it->first);
        }
    }

    for (int channelId : expired)
    {
        std::map<int, std::unique_ptr<MCChannel>>::iterator it = channels.find(channelId);
        if (it == channels.end())
        {
            continue;
        }
        it->second->close();
        NetEvent event;
        event.type = NetEvent::Type::Error;
        event.clientId = channelId;
        event.error = MCERROR_FAILED;
        postEvent(std::move(event));
        channels.erase(it);
    }
}

void MCNetPump::Impl::pumpOnce()
{
    processCommands();
    selectOnce();
    checkTimeouts();
}

void MCNetPump::Impl::ioLoop()
{
#if !defined(__EMSCRIPTEN__)
    while (running)
    {
        {
            std::unique_lock<std::mutex> lock(mutex);
            condition.wait_for(lock, std::chrono::milliseconds(10), [this]() {
                return !running || !commands.empty();
            });
        }

        if (!running)
        {
            break;
        }

        pumpOnce();
    }
#endif
}

void MCNetPump::Impl::dispatchEvents()
{
    std::deque<NetEvent> pending = takeEvents();
    for (NetEvent& event : pending)
    {
        if (event.udp)
        {
            std::map<int, MCUdpClientImpl*>::iterator it = udpClients.find(event.clientId);
            if (it != udpClients.end())
            {
                it->second->onEvent(event);
            }
            continue;
        }

        std::map<int, MCClientImpl*>::iterator it = clients.find(event.clientId);
        if (it != clients.end())
        {
            it->second->onEvent(event);
        }
    }
}

void MCNetPump::Impl::reapClients()
{
    for (std::map<int, MCClientImpl*>::iterator it = clients.begin(); it != clients.end();)
    {
        MCClientImpl* client = it->second;
        if (client->deleteRequested())
        {
            it = clients.erase(it);
            delete client;
        }
        else
        {
            ++it;
        }
    }

    for (std::map<int, MCUdpClientImpl*>::iterator it = udpClients.begin(); it != udpClients.end();)
    {
        MCUdpClientImpl* client = it->second;
        if (client->deleteRequested())
        {
            it = udpClients.erase(it);
            delete client;
        }
        else
        {
            ++it;
        }
    }
}

void MCNetPump::Impl::tick()
{
#if defined(__EMSCRIPTEN__)
    pumpOnce();
#endif

    dispatchEvents();
    reapClients();
}


MCNetPump::MCNetPump() : m_Impl(new Impl())
{
}

MCNetPump::~MCNetPump()
{
}

MCNetPump& MCNetPump::instance()
{
    static MCNetPump* pump = new MCNetPump();
    return *pump;
}

void MCNetPump::start()
{
    MCSocket::startUp();
    m_Impl->startThread();
}

void MCNetPump::tick()
{
    m_Impl->tick();
}

MCClientDelegate* MCNetPump::createClient(const char* host, const char* port)
{
    if (host == nullptr || port == nullptr)
    {
        return nullptr;
    }

    start();
    const int id = ++m_Impl->nextId;
    MCClientImpl* client = new MCClientImpl(m_Impl.get(), id, host, port);
    m_Impl->clients[id] = client;
    return client;
}

MCClientDelegate* MCNetPump::createUdpClient(const char* host, const char* port)
{
#if defined(__EMSCRIPTEN__)
    (void)host;
    (void)port;
    return nullptr;
#else
    if (host == nullptr || port == nullptr)
    {
        return nullptr;
    }

    start();
    const int id = ++m_Impl->nextId;
    MCUdpClientImpl* client = new MCUdpClientImpl(m_Impl.get(), id, host, port);
    m_Impl->udpClients[id] = client;
    return client;
#endif
}
MCClientDelegate* MCClientFactory::createClient(const char* host, const char* port)
{
    return MCNetPump::instance().createClient(host, port);
}

MCClientDelegate* MCUdpClientFactory::createClient(const char* host, const char* port)
{
    return MCNetPump::instance().createUdpClient(host, port);
}

}  // namespace plugin
}  // namespace cocos2d
