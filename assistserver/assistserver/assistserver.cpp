// assistserver.cpp : 此文件包含 "main" 函数。程序执行将在此处开始并结束。
//

#include <iostream>
#include "redispool/redispool.h"
#include "pb/pb_common.pb.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <utility>
#include <queue>
#include <deque>
#include <chrono>
#include <thread>
#include <exception>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

// tcp_server / ws_server 统一使用 boost::asio（beast 依赖 boost::asio）
#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;

#include "spdlog\spdlog.h"

// ---------------------------------------------------------------------------
// 全局唯一的会话 token 分配器。
// tcp_server 与 ws_server 共用同一个分配器后，token 在进程内全局唯一：
// 回包时只拿到一个 token，也能判断它属于哪个 server，不会出现 TCP token
// 与 WebSocket token 撞车的问题。
// ---------------------------------------------------------------------------
namespace assistserver {

using session_token = long;

class session_token_allocator {
public:
    session_token_allocator() = default;
    session_token_allocator(const session_token_allocator&) = delete;
    session_token_allocator& operator=(const session_token_allocator&) = delete;

    // 分配下一个 token（从 1 开始，0 保留给“无会话”，例如 UDP）。
    session_token next() {
        return m_nextToken.fetch_add(1, std::memory_order_relaxed);
    }

    // 当前已分配的最大值（仅用于日志/调试）。
    session_token peek() const {
        return m_nextToken.load(std::memory_order_relaxed);
    }

private:
    std::atomic<session_token> m_nextToken{1};
};

using session_token_allocator_ptr = std::shared_ptr<session_token_allocator>;

} // namespace assistserver

static
time_t getMs() {
    std::chrono::time_point<std::chrono::system_clock, std::chrono::milliseconds> tp = std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
    auto tmp = std::chrono::duration_cast<std::chrono::milliseconds>(tp.time_since_epoch());
    return tmp.count();
}
static
int room_player_count = 1;

using asio::ip::tcp;
class session : public std::enable_shared_from_this<session> {
public:
    session(std::shared_ptr<tcp::socket> socket, asio::io_service::strand strand, LONG token, std::function<void(LONG)> cbRemove, std::function<void(LONG,int,const std::string&)> cbHandleData) :
        socket_(socket), strand_(strand), tokenid(token), m_cbRemove(cbRemove), m_cbHandleData(cbHandleData), bSending(false)
    {
        memset(data_, 0, sizeof(data_));
    }

    void start() {
        do_read();
    }

    void close() {
        // 可能被读/写回调并发调用，只处理一次
        if (m_closed.exchange(true)) {
            return;
        }
        boost::system::error_code ignored_ec;
        (*socket_).shutdown(tcp::socket::shutdown_both, ignored_ec);
        (*socket_).close(ignored_ec);
        if (m_cbRemove) {
            m_cbRemove(tokenid);
        }
    }

    /*协议格式：数据长度(4字节)|数据*/
    void send(int protocol, const std::string& data) {
        pb_common::data_head pb_head;
        pb_head.set_protocol_code(protocol);
        pb_head.set_data_len(data.size());
        pb_head.set_data_str(data);
        unsigned int size = pb_head.ByteSizeLong();
        write(std::string((char*)&size, sizeof(size)) + pb_head.SerializeAsString());
    }

    void hander_data(const std::string& data) {
        pb_common::data_head head;
        auto ret = head.ParseFromString(data);
        if (!ret) { return; }
        // 直接使用 data_str：data_head 是二进制 protobuf，不能按长度差/substr 推算
        if (m_cbHandleData) {
            m_cbHandleData(tokenid, head.protocol_code(), head.data_str());
        }
    }

    void do_read() {
        auto self(shared_from_this());
        asio::async_read(*socket_, asio::buffer(data_, head),
            asio::bind_executor(strand_,
                [this, self](boost::system::error_code ec, std::size_t length)
                {
                    if (!ec) {
                        auto len = *((unsigned int*)(data_));
                        memset(data_, 0, sizeof(data_));
                        if (len == 0 || len > max_length) {
                            close();
                            return;
                        }
                        asio::async_read(*socket_, asio::buffer(data_, len),
                            asio::bind_executor(strand_,
                                [this, self, len](boost::system::error_code ec, std::size_t length)
                                {
                                    if (!ec) {
                                        // 必须按 len 构造（payload 是二进制，可能包含 '\0'）；
                                        // 投递时带上 self，避免 session 在任务执行前被销毁
                                        auto self2 = shared_from_this();
                                        strand_.post([self2, this, payload = std::string(data_, len)]() {
                                            hander_data(payload);
                                        });
                                        memset(data_, 0, sizeof(data_));
                                        do_read();
                                    }
                                    else {
                                        close();
                                    }
                                }
                            )
                        );
                    }
                    else {
                        close();
                    }
                }
            )
        );
    }

    void write(const std::string& msg) {
        std::lock_guard<std::mutex> lk(lock_msg);
        bool write_in_progress = !write_msgs_.empty();
        write_msgs_.push_back(msg);
        if (!write_in_progress) {
            do_write();
        }
    }

    void do_write() {
        // 回调必须持有 self：close() 会从 m_mapSessions 移除 session，
        // 若这里只捕获 this，写完成后访问的将是已释放对象（use-after-free）
        auto self(shared_from_this());
        asio::async_write((*socket_), asio::buffer(write_msgs_.front().data(), write_msgs_.front().length()),
            asio::bind_executor(strand_,
                [this, self](boost::system::error_code ec, std::size_t length)
                {
                    if (!ec) {
                        std::lock_guard<std::mutex> lk(lock_msg);
                        write_msgs_.pop_front();
                        if (!write_msgs_.empty()) {
                            do_write();
                        }
                    }
                    else {
                        close();
                    }
                }
            )
        );
    }

    LONG tokenid;
    std::shared_ptr<tcp::socket> socket_;
    asio::io_service::strand strand_;
    enum { max_length = 1024, head = 4 };
    char data_[max_length];
    std::mutex lock_msg;
    bool bSending;
    std::atomic<bool> m_closed{ false };
    std::deque<std::string> write_msgs_;
    std::function<void(LONG)> m_cbRemove;
    std::function<void(LONG,int,const std::string&)> m_cbHandleData;
};
class tcp_server {
public:
    tcp_server(std::shared_ptr<asio::io_service> io, std::string strIp, int port, std::function<void(LONG,int,const std::string&)> cb, std::function<void(LONG)> rm_session_cb,
        assistserver::session_token_allocator_ptr tokens = nullptr) :
        m_pContext(io), m_callback(cb), m_lTokenId(1), m_tcpSessionRemoveCb(rm_session_cb),
        m_pTokenAllocator(tokens ? std::move(tokens) : std::make_shared<assistserver::session_token_allocator>())
    {
        auto size = std::thread::hardware_concurrency();
        for (size_t i = 0; i < size; ++i) {
            m_pStrands.emplace_back(std::make_unique<asio::io_service::strand>(*m_pContext));
        }
        m_pThread = std::make_unique<std::thread>(
            [=]() {
                std::vector<std::thread> threads;
                for (size_t i = 0; i < size; ++i) {
                    threads.emplace_back([&]() {
                            asio::io_service::work work(*m_pContext);
                            m_pContext->run();
                        }
                    );
                }
                for (size_t i = 0; i < threads.size(); ++i) {
                    threads[i].join();
                }
            }
        );

        m_pAcceptor = std::make_unique<tcp::acceptor>(*m_pContext);
        tcp::resolver resolver(*m_pContext);
        auto query = tcp::resolver::query(strIp, std::to_string(port));
        tcp::endpoint endpoint(*resolver.resolve(query));
        m_pAcceptor->open(endpoint.protocol());
        m_pAcceptor->set_option(tcp::acceptor::reuse_address(TRUE));
        m_pAcceptor->bind(endpoint);
        m_pAcceptor->listen();
        for (auto i = 0; i < 10; ++i) {
            do_accept();
        }
    }
    ~tcp_server() {

    }

    void do_accept()
    {
        auto socket_ = std::make_shared<tcp::socket>(*m_pContext);
        m_pAcceptor->async_accept(*socket_,
            [this,socket_](boost::system::error_code ec)
            {
                if (!ec) {
                    // token 由共享分配器生成，保证与 ws_server 的 token 不冲突
                    auto token = static_cast<LONG>(m_pTokenAllocator->next());
                    const auto& strand = m_pStrands[token % m_pStrands.size()];
                    std::lock_guard<std::mutex> lk(lock_session);
                    m_mapSessions[token] = std::make_shared<session>(socket_, *strand, token,
                        [this](LONG token) {
                            {
                                std::lock_guard<std::mutex> lk(lock_session);
                                m_mapSessions.erase(token);
                            }
                            if (m_tcpSessionRemoveCb) {
                                m_tcpSessionRemoveCb(token);
                            }
                        },
                        m_callback
                    );
                    m_mapSessions[token]->start();
                }
                do_accept();
            }
        );
    }

    void tcp_send(LONG token, int protocal, const std::string& data)
    {
        std::lock_guard<std::mutex> lk(lock_session);
        if (m_mapSessions.find(token) == m_mapSessions.end()) { return; }
        if (!m_mapSessions[token].get()) {
            return;
        }
        m_mapSessions[token].get()->send(protocal, data);
    }

    LONG m_lTokenId;
    std::unique_ptr<std::thread> m_pThread;
    std::unique_ptr<tcp::acceptor> m_pAcceptor;
    std::shared_ptr<asio::io_service> m_pContext;
    std::vector<std::unique_ptr<asio::io_service::strand>> m_pStrands;
    std::function<void(LONG, int, const std::string&)> m_callback;
    std::function<void(LONG)> m_tcpSessionRemoveCb;
    assistserver::session_token_allocator_ptr m_pTokenAllocator;
    std::mutex lock_session;
    std::map<LONG, std::shared_ptr<session>> m_mapSessions;
};

// ===========================================================================
// WebSocket 服务器（boost::beast + asio）
//
// 结构刻意与上面的 tcp_server 保持一致：
//   ws_session : 单条连接，负责握手、收消息、写队列、关闭（对应 session）；
//   ws_server  : 监听、accept、token 分配、会话表、定向发送（对应 tcp_server）。
//
// 应用层封包与 tcp_server 完全相同：数据长度(4字节)|pb_common::data_head，
// 所以客户端 SocketWS 的 TCP 通道可以原样复用现有业务协议。
// WS 协议本身（HTTP Upgrade、掩码、分片、ping/pong、close）全部交给
// boost::beast，不再自己实现编解码。
// ===========================================================================
namespace ws_detail {

// 与旧实现一致的单条消息上限
constexpr std::size_t kMaxMessageSize = 4 * 1024 * 1024;

inline void append_u32_le(std::string& out, std::uint32_t value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>((value >> 16) & 0xFF));
    out.push_back(static_cast<char>((value >> 24) & 0xFF));
}

inline std::uint32_t read_u32_le(const char* data) {
    return (static_cast<std::uint32_t>(static_cast<unsigned char>(data[0]))) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(data[1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(data[2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(data[3])) << 24);
}

// (protocol, data) -> data_head -> 4 字节长度头 + data_head
inline std::string encode_message(int protocol, const std::string& data) {
    pb_common::data_head head;
    head.set_protocol_code(protocol);
    head.set_data_len(static_cast<google::protobuf::int32>(data.size()));
    head.set_data_str(data);

    const std::string body = head.SerializeAsString();
    std::string payload;
    payload.reserve(sizeof(std::uint32_t) + body.size());
    append_u32_le(payload, static_cast<std::uint32_t>(body.size()));
    payload.append(body);
    return payload;
}

inline bool decode_data_head(const char* data, std::size_t len, int& protocol, std::string& body) {
    if (data == nullptr || len == 0 ||
        len > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    pb_common::data_head head;
    if (!head.ParseFromArray(data, static_cast<int>(len))) {
        return false;
    }
    protocol = head.protocol_code();
    body = head.data_str();
    return true;
}

// 4 字节长度头 + data_head -> (protocol, data)
// 兼容没有长度头的客户端：此时按整包 data_head 解析（与旧实现一致）
inline bool decode_message(const std::string& payload, int& protocol, std::string& body) {
    constexpr std::size_t kHeadSize = sizeof(std::uint32_t);
    if (payload.size() >= kHeadSize) {
        const std::uint32_t body_len = read_u32_le(payload.data());
        if (body_len <= payload.size() - kHeadSize &&
            decode_data_head(payload.data() + kHeadSize, body_len, protocol, body)) {
            return true;
        }
    }
    return decode_data_head(payload.data(), payload.size(), protocol, body);
}

} // namespace ws_detail

class ws_session : public std::enable_shared_from_this<ws_session> {
public:
    ws_session(std::shared_ptr<tcp::socket> socket,
               asio::io_service::strand strand,
               LONG token,
               std::function<void(LONG)> cbRemove,
               std::function<void(LONG, int, const std::string&)> cbHandleData) :
        tokenid(token), m_ws(std::move(*socket)), m_strand(strand),
        m_cbRemove(cbRemove), m_cbHandleData(cbHandleData)
    {
        // 业务消息统一使用 binary 帧（beast 默认 text），与旧实现保持一致
        m_ws.binary(true);
        m_ws.read_message_max(ws_detail::kMaxMessageSize);
    }

    // 开始 WebSocket 握手（HTTP Upgrade 由 beast 完成）
    void start() {
        do_accept();
    }

    void close() {
        // 可能被任意线程调用，统一投递到 strand，保证 ws 状态只在 strand 上修改
        auto self(shared_from_this());
        asio::post(m_strand, [this, self]() { do_close(); });
    }

    /* 协议格式：WebSocket binary 消息，负载与 tcp_server 一致：数据长度(4字节)|data_head */
    void send(int protocol, const std::string& data) {
        std::string payload = ws_detail::encode_message(protocol, data);
        auto self(shared_from_this());
        asio::post(m_strand, [this, self, payload = std::move(payload)]() {
            if (m_closed) {
                return;
            }
            m_writeMsgs.push_back(std::move(payload));
            if (!m_writing) {
                do_write();
            }
        });
    }

    void hander_data(const std::string& data) {
        int protocol = 0;
        std::string body;
        if (!ws_detail::decode_message(data, protocol, body)) {
            printf("[ws] token=%ld invalid application message (size=%zu)\n",
                (long)tokenid, data.size());
            return;
        }
        if (m_cbHandleData) {
            m_cbHandleData(tokenid, protocol, body);
        }
    }

    void do_accept() {
        auto self(shared_from_this());
        m_ws.async_accept(asio::bind_executor(m_strand,
            [this, self](boost::system::error_code ec) {
                if (ec) {
                    printf("[ws] token=%ld handshake failed: %s\n",
                        (long)tokenid, ec.message().c_str());
                    do_close();
                    return;
                }
                printf("[ws] handshake ok token=%ld\n", (long)tokenid);
                do_read();
            }
        ));
    }

    void do_read() {
        if (m_closed) {
            return;
        }
        auto self(shared_from_this());
        m_ws.async_read(m_readBuffer, asio::bind_executor(m_strand,
            [this, self](boost::system::error_code ec, std::size_t length) {
                if (ec) {
                    // 正常关闭/主动关闭不算错误
                    if (ec != websocket::error::closed &&
                        ec != boost::asio::error::operation_aborted &&
                        ec != boost::asio::error::eof) {
                        printf("[ws] token=%ld read error: %s\n",
                            (long)tokenid, ec.message().c_str());
                    }
                    do_close();
                    return;
                }
                (void)length;
                std::string message = beast::buffers_to_string(m_readBuffer.data());
                m_readBuffer.consume(m_readBuffer.size());
                hander_data(message);
                do_read();
            }
        ));
    }

    void do_write() {
        if (m_closed) {
            return;
        }
        if (m_writeMsgs.empty()) {
            m_writing = false;
            return;
        }

        m_writing = true;
        auto self(shared_from_this());
        m_ws.binary(true);
        m_ws.async_write(asio::buffer(m_writeMsgs.front()), asio::bind_executor(m_strand,
            [this, self](boost::system::error_code ec, std::size_t length) {
                if (ec) {
                    // 关连接会取消未完成的写；此时这次写已经结束，可以安全清队列
                    m_writeMsgs.clear();
                    m_writing = false;
                    if (ec != boost::asio::error::operation_aborted) {
                        printf("[ws] token=%ld write error: %s\n",
                            (long)tokenid, ec.message().c_str());
                    }
                    do_close();
                    return;
                }
                (void)length;
                if (!m_writeMsgs.empty()) {
                    m_writeMsgs.pop_front();
                }
                m_writing = false;
                if (!m_closed && !m_writeMsgs.empty()) {
                    do_write();
                }
            }
        ));
    }

    void do_close() {
        // 读/写/主动关闭可能并发调用，只处理一次
        if (m_closed.exchange(true)) {
            return;
        }
        // 注意：不要清空 m_writeMsgs。若还有 async_write 在途，beast/asio 仍持有
        // front() 的指针，提前释放会造成悬空；等在途写回调里再清理。
        m_writing = false;
        boost::system::error_code ignored_ec;
        m_ws.next_layer().shutdown(tcp::socket::shutdown_both, ignored_ec);
        m_ws.next_layer().close(ignored_ec);
        if (m_cbRemove) {
            auto cbRemove = std::move(m_cbRemove);
            m_cbRemove = nullptr;
            cbRemove(tokenid);
        }
    }

public:
    LONG tokenid;
    websocket::stream<tcp::socket> m_ws;
    asio::io_service::strand m_strand;
    beast::flat_buffer m_readBuffer;
    std::deque<std::string> m_writeMsgs;
    bool m_writing = false;
    std::atomic<bool> m_closed{ false };
    std::function<void(LONG)> m_cbRemove;
    std::function<void(LONG, int, const std::string&)> m_cbHandleData;
};

class ws_server {
public:
    ws_server(std::shared_ptr<asio::io_service> io, std::string strIp, int port,
        std::function<void(LONG, int, const std::string&)> cb, std::function<void(LONG)> rm_session_cb,
        assistserver::session_token_allocator_ptr tokens = nullptr) :
        m_pContext(io), m_callback(cb), m_wsSessionRemoveCb(rm_session_cb),
        m_pTokenAllocator(tokens ? std::move(tokens) : std::make_shared<assistserver::session_token_allocator>())
    {
        // io_service 的 run() 线程由 tcp_server 提供，两者共用同一个 io_service
        auto size = std::thread::hardware_concurrency();
        if (0 == size) {
            size = 1;
        }
        for (size_t i = 0; i < size; ++i) {
            m_pStrands.emplace_back(std::make_unique<asio::io_service::strand>(*m_pContext));
        }

        m_pAcceptor = std::make_unique<tcp::acceptor>(*m_pContext);
        tcp::resolver resolver(*m_pContext);
        auto query = tcp::resolver::query(strIp, std::to_string(port));
        tcp::endpoint endpoint(*resolver.resolve(query));
        m_pAcceptor->open(endpoint.protocol());
        m_pAcceptor->set_option(tcp::acceptor::reuse_address(TRUE));
        m_pAcceptor->bind(endpoint);
        m_pAcceptor->listen();
        for (auto i = 0; i < 10; ++i) {
            do_accept();
        }
        printf("[ws] listening on %s:%d\n", strIp.c_str(), port);
    }

    ~ws_server() {
        if (m_pAcceptor) {
            boost::system::error_code ignored_ec;
            m_pAcceptor->close(ignored_ec);
        }

        std::map<LONG, std::shared_ptr<ws_session>> sessions;
        {
            std::lock_guard<std::mutex> lk(lock_session);
            sessions.swap(m_mapSessions);
        }
        for (auto& iter : sessions) {
            iter.second->close();
        }
    }

    void do_accept()
    {
        auto socket_ = std::make_shared<tcp::socket>(*m_pContext);
        m_pAcceptor->async_accept(*socket_,
            [this, socket_](boost::system::error_code ec)
            {
                if (!ec) {
                    // token 由共享分配器生成，保证与 tcp_server 的 token 不冲突
                    auto token = static_cast<LONG>(m_pTokenAllocator->next());
                    const auto& strand = m_pStrands[token % m_pStrands.size()];
                    std::lock_guard<std::mutex> lk(lock_session);
                    m_mapSessions[token] = std::make_shared<ws_session>(socket_, *strand, token,
                        [this](LONG token) {
                            {
                                std::lock_guard<std::mutex> lk(lock_session);
                                m_mapSessions.erase(token);
                            }
                            if (m_wsSessionRemoveCb) {
                                m_wsSessionRemoveCb(token);
                            }
                        },
                        m_callback
                    );
                    m_mapSessions[token]->start();
                }
                do_accept();
            }
        );
    }

    void ws_send(LONG token, int protocal, const std::string& data)
    {
        std::lock_guard<std::mutex> lk(lock_session);
        auto iter = m_mapSessions.find(token);
        if (iter == m_mapSessions.end() || !iter->second) {
            return;
        }
        iter->second->send(protocal, data);
    }

    bool has_session(LONG token) const
    {
        std::lock_guard<std::mutex> lk(lock_session);
        return m_mapSessions.find(token) != m_mapSessions.end();
    }

public:
    std::unique_ptr<tcp::acceptor> m_pAcceptor;
    std::shared_ptr<asio::io_service> m_pContext;
    std::vector<std::unique_ptr<asio::io_service::strand>> m_pStrands;
    std::function<void(LONG, int, const std::string&)> m_callback;
    std::function<void(LONG)> m_wsSessionRemoveCb;
    assistserver::session_token_allocator_ptr m_pTokenAllocator;
    mutable std::mutex lock_session;
    std::map<LONG, std::shared_ptr<ws_session>> m_mapSessions;
};

using asio::ip::udp;
class udp_server {
public:
    udp_server(asio::io_context& io_context, short port, std::function<void(const std::string&,const udp::endpoint&,LONG)> cb)
        : socket_(io_context, udp::endpoint(udp::v4(), port)), m_callback(cb)
    {
        memset(data_, 0, max_length);
        do_receive();
    }
    ~udp_server() {

    }

    void do_receive()
    {
        socket_.async_receive_from(asio::buffer(data_, max_length), sender_endpoint_,
            [this](boost::system::error_code ec, std::size_t bytes_recvd) {
                if (!ec && bytes_recvd > 0) {
                    if (m_callback) {
                        // 第三个参数 0 表示真实 UDP 包；WebSocket 的 UDP 通道会传自己的 token
                        m_callback(std::string(data_, bytes_recvd), sender_endpoint_, 0);
                    }
                }
                do_receive();
            }
        );
    }

    void update_udp_session(int token, const udp::endpoint& ed)
    {
        std::lock_guard<std::mutex> lk(lock_udp);
        udp_sessions[token] = ed;
    }

    void send_data(int token, const std::string& data)
    {
        udp::endpoint ed;
        {
            std::lock_guard<std::mutex> lk(lock_udp);
            if (udp_sessions.find(token) == udp_sessions.end()) { return; }
            ed = udp_sessions[token];
        }
        // send too much data may fail!
        socket_.send_to(asio::buffer(data.c_str(), data.size()), ed);
        //socket_.async_send_to(asio::buffer(data.c_str(), data.size()), ed,
        //    [this](boost::system::error_code ec, std::size_t bytes_sent) {
        //        // do nothing
        //        if (ec) {
        //            int s = 1;
        //        }
        //    }
        //);
    }

    void udp_send(LONG token, int protocal, int len, const std::string& data)
    {
        pb_common::data_head pb_head;
        pb_head.set_protocol_code(protocal);
        pb_head.set_data_len(len);
        pb_head.set_data_str(data);
        send_data(token, pb_head.SerializeAsString());
    }

public:
    udp::socket socket_;
    udp::endpoint sender_endpoint_;
    enum { max_length = 10240 };
    char data_[max_length];
    std::function<void(const std::string&,const udp::endpoint&,LONG)> m_callback;
    std::mutex lock_udp;
    std::map<int, udp::endpoint> udp_sessions;
};

class gameserver;
class gameplayer {
public:
    gameplayer(int userid, LONG token, int state, int index) :
        m_userid(userid), m_token(token), m_state(state), m_index(index), m_close(0) {

    }
    ~gameplayer() {

    }
    int m_userid;
    int m_token;
    int m_state;
    int m_index;
    int m_close;
};
class gameroom {
public:
    gameroom() :
        game_start(false), all_ready(false), currentFrame(0), tTimeSeed(0) {

    }
    ~gameroom() {

    }
    void start_game(gameserver* pServer, int playercount);
    void input_frame(int userid, int frameid, const pb_common::data_ope& frame) {
        std::lock_guard<std::mutex> lk(lock_frames);
        if (frame_sync.find(userid) == frame_sync.end()) {
            frame_sync.insert(std::make_pair(userid, frame.ackframeid()));
        }
        if (frame_sync[userid] < frame.ackframeid()) {
            frame_sync[userid] = frame.ackframeid();
        }
        frames_[currentFrame][userid].insert(std::make_pair(frameid, frame));
    }
    void input_frame_spectater(int userid, int frameid, const pb_common::data_ope& frame) {
        std::lock_guard<std::mutex> lk(lock_frames);
        if (frame_sync_spectater.find(userid) == frame_sync_spectater.end()) {
            frame_sync_spectater.insert(std::make_pair(userid, frame.ackframeid()));
        }
        if (frame_sync_spectater[userid] < frame.ackframeid()) {
            frame_sync_spectater[userid] = frame.ackframeid();
        }
    }
    void pack_frames(int begin_frame, int frameid, pb_common::data_frames& frames);
    void broadcast_frames(gameserver* pServer, std::shared_ptr<gameplayer>& player, int frameid, LONG token, int flag);
    void verifyHash(int frameid) {
        auto& data = verify_[frameid];
        std::string firstHash = "";
        bool matched = true;
        std::vector<int> mismatchedUsers;
        for (auto& iter : data) {
            if (firstHash == "") {
                firstHash = iter.second;
            }
            else if (iter.second != firstHash) {
                matched = false;
                mismatchedUsers.push_back(iter.first);
            }
        }
        if (matched) {
            printf("frameid %04d hashcode %s verify success.\n", frameid, firstHash.c_str());
        }
        else {
            string strHashFailed = "";
            for (auto& iter : data) {
                strHashFailed += to_string(iter.first);
                strHashFailed += std::string(":");
                strHashFailed += std::string(iter.second);
                strHashFailed += std::string(" ");
            }
            //requestResync(frameId);
            printf("frameid %04d verify failed info %s.\n", frameid, strHashFailed.c_str());
        }

        data.erase(frameid);
    }

    bool all_ready;
    bool game_start;
    std::map<int, std::shared_ptr<gameplayer>> m_mapPlayer;
    std::map<int, std::shared_ptr<gameplayer>> m_mapSpectater;
    std::mutex lock_frames;
    int currentFrame;
    std::map<int, std::map<int, std::map<int, pb_common::data_ope>>> frames_;
    std::map<int, int> frame_sync;
    std::map<int, int> frame_sync_spectater;
    time_t tTimeSeed;
    std::map<int, std::map<int, std::string>> verify_;
};
class gameserver : public tcp_server, public udp_server {
public:

    void reqRegister(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_user_register _register;
        if (!_register.ParseFromString(real_data)) { return; }
        pb_common::data_user_register_response rsp;
        rsp.set_return_code(0);
        std::string ani;
        do {
            auto res = m_pRedisPool->get(0)->RedisCommand(ani, "INCRBY user_id_generator 1");
            rsp.set_return_code(1);
            rsp.set_userid(atoi(ani.c_str()));
            /*{
                std::lock_guard<std::mutex> lklk(lock_token);
                m_mapTokenUserId[token] = rsp.userid();
            }*/
        } while (0);
        send_tcp_channel(token, pb_common::protocol_code::protocol_register_response, rsp.SerializeAsString());
    }
    void reqLogin(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_user_login _login;
        if (!_login.ParseFromString(real_data)) { return; }
        pb_common::data_user_login_response rsp;
        rsp.set_userid(_login.userid());
        {
            std::lock_guard<std::mutex> lklk(lock_token);
            m_mapTokenUserId[token] = rsp.userid();
        }
        {
            std::lock_guard<std::mutex> lk(lock_room);
            for (const auto& room : m_mapRoom) {
                if (!room.second->game_start) { continue; }
                for (const auto& player : room.second->m_mapPlayer) {
                    if (player.first == _login.userid()) {
                        rsp.set_ingame(1);
                        rsp.set_roomid(room.first);
                        rsp.set_frameid(0);
                        break;
                    }
                }
                if (rsp.ingame() != 0) {
                    auto begin = rsp.mutable_begin();
                    begin->set_rand_seed(room.second->tTimeSeed);
                    for (auto& iter : room.second->m_mapPlayer) {
                        auto playerinfo = begin->add_playerinfos();
                        auto player = iter.second.get();
                        if (playerinfo && player) {
                            playerinfo->set_userid(iter.second.get()->m_userid);
                            playerinfo->set_index(iter.second.get()->m_index);
                        }
                    }
                    break;
                }
            }
        }
        send_tcp_channel(token, pb_common::protocol_code::protocol_login_reponse, rsp.SerializeAsString());
    }
    void reqJoinRoom(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_user_join_room _room;
        if (!_room.ParseFromString(real_data)) { return; }
        pb_common::data_user_join_room_response rsp;
        rsp.set_userid(_room.userid());
        rsp.set_flag(_room.flag());
        auto flag = _room.flag();
        if (0 == flag) {
            std::lock_guard<std::mutex> lk(lock_room);
            for (auto& iter : m_mapRoom) {
                if (iter.second->game_start) { continue; }
                rsp.set_roomid(iter.first);
                break;
            }
            if (rsp.roomid() <= 0) {
                rsp.set_roomid(m_nIncrRoomId++);
                m_mapRoom.insert(std::make_pair(rsp.roomid(), std::make_shared<gameroom>()));
            }
            auto index = m_mapRoom[rsp.roomid()]->m_mapPlayer.size() + 1;
            auto player = std::make_shared<gameplayer>(_room.userid(), token, 0, index);
            m_mapRoom[rsp.roomid()]->m_mapPlayer.insert(std::make_pair(_room.userid(), player));
        }
        else {
            std::lock_guard<std::mutex> lk(lock_room);
            for (auto& iter : m_mapRoom) {
                if (iter.second->game_start) {
                    rsp.set_roomid(iter.first);
                    if (iter.second->m_mapSpectater.find(_room.userid()) == iter.second->m_mapSpectater.end()) {
                        auto index = m_mapRoom[rsp.roomid()]->m_mapSpectater.size() + 1;
                        auto player = std::make_shared<gameplayer>(_room.userid(), token, 0, index);
                        m_mapRoom[rsp.roomid()]->m_mapSpectater.insert(std::make_pair(_room.userid(), player));
                    }
                    auto begin = rsp.mutable_begin();
                    begin->set_rand_seed(iter.second->tTimeSeed);
                    for (auto& iter : iter.second->m_mapPlayer) {
                        auto playerinfo = begin->add_playerinfos();
                        auto player = iter.second.get();
                        if (playerinfo && player) {
                            playerinfo->set_userid(iter.second.get()->m_userid);
                            playerinfo->set_index(iter.second.get()->m_index);
                        }
                    }
                    break;
                }
            }
        }
        send_tcp_channel(token, pb_common::protocol_code::protocol_join_room_response, rsp.SerializeAsString());
    }
    void reqReady(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_ready _ready;
        if (!_ready.ParseFromString(real_data)) { return; }
        pb_common::data_ready_response rsp;
        rsp.set_userid(_ready.userid());
        rsp.set_roomid(_ready.roomid());
        rsp.set_return_code(0);
        do {
            std::lock_guard<std::mutex> lk(lock_room);
            if (m_mapRoom.find(_ready.roomid()) == m_mapRoom.end()) { break; }
            else {
                const auto& room = m_mapRoom[_ready.roomid()];
                if (room->m_mapPlayer.find(_ready.userid()) != room->m_mapPlayer.end()) {
                    auto& players = room->m_mapPlayer;
                    players[_ready.userid()]->m_state = 1;
                    break;
                }
                if (room->m_mapSpectater.find(_ready.userid()) != room->m_mapSpectater.end()) {
                    auto& players = room->m_mapSpectater;
                    players[_ready.userid()]->m_state = 1;
                    break;
                }
            }
        } while (0);
        rsp.set_return_code(1);
        send_tcp_channel(token, pb_common::protocol_code::protocol_ready_response, rsp.SerializeAsString());
    }
    void reqLeaveRoom(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_user_leave_room _lv;
        if (!_lv.ParseFromString(real_data)) { return; }
        pb_common::data_user_leave_room_response rsp;
        int userid = _lv.userid();
        {
            std::lock_guard<std::mutex> lk(lock_room);
            for (auto& iter : m_mapRoom) {
                auto& players = iter.second->m_mapPlayer;
                if (players.find(userid) != players.end()) {
                    rsp.set_userid(userid);
                    rsp.set_roomid(iter.first);
                    for (auto& it : players) {
                        send_tcp_channel(it.second->m_token, pb_common::protocol_code::protocol_leave_room_response, rsp.SerializeAsString());
                    }
                    players.erase(userid);
                }
            }
        }
    }
    void reqRepairFrames(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_repair_frames _repair;
        if (!_repair.ParseFromString(real_data)) { return; }
        int userid = _repair.userid();
        int roomid = _repair.roomid();
        {
            std::lock_guard<std::mutex> lk(lock_room);
            if (m_mapRoom.find(roomid) == m_mapRoom.end()) {
                return;
            }
            auto& room = m_mapRoom[roomid];
            if (room->m_mapPlayer.find(userid) == room->m_mapPlayer.end()) {
                return;
            }
            room->broadcast_frames(this, room->m_mapPlayer[userid], room->currentFrame, token, _repair.flag());
        }
    }
    void reqSyncVerify(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_sync_verify _verify;
        if (!_verify.ParseFromString(real_data)) { return; }
        int userid = _verify.userid();
        int roomid = _verify.roomid();
        int frameid = _verify.frameid();
        {
            std::lock_guard<std::mutex> lk(lock_room);
            if (m_mapRoom.find(roomid) == m_mapRoom.end()) {
                return;
            }
            auto& room = m_mapRoom[roomid];
            if (room->m_mapPlayer.find(userid) == room->m_mapPlayer.end()) {
                return;
            }
            room->verify_[frameid].insert(std::make_pair(userid, _verify.statehash()));
            if (room->verify_[frameid].size() >= room_player_count) {
                room->verifyHash(frameid);
            }
        }
    }
    void reqFrameWs(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_ope frame;
        if (!frame.ParseFromString(real_data)) { return; }
        auto userid = frame.userid();
        // Web 端 UDP 语义走独立的 WS 连接：记录 userid -> 该连接 token，
        // 服务端广播 protocol_frame 时才能发回这条连接（而不是控制连接）
        bind_ws_udp_client(userid, token);
        std::lock_guard<std::mutex> lk(lock_room);
        for (auto& iter : m_mapRoom) {
            if (iter.second->game_start && iter.second->m_mapPlayer.find(userid) != iter.second->m_mapPlayer.end()) {
                iter.second->input_frame(userid, frame.frameid(), frame);
                break;
            }
            if (iter.second->game_start && iter.second->m_mapSpectater.find(userid) != iter.second->m_mapSpectater.end()) {
                iter.second->input_frame_spectater(userid, frame.frameid(), frame);
                break;
            }
        }
    }
    void reqFrame(const std::string& data, const udp::endpoint& ed, LONG wsToken) {
        pb_common::data_ope frame;
        if (!frame.ParseFromString(data)) { return; }
        auto userid = frame.userid();
        // 原生 UDP：记录 userid -> endpoint，并清掉可能残留的 WS 绑定
        bind_udp_client(userid, ed, wsToken);
        std::lock_guard<std::mutex> lk(lock_room);
        for (auto& iter : m_mapRoom) {
            if (iter.second->game_start && iter.second->m_mapPlayer.find(userid) != iter.second->m_mapPlayer.end()) {
                iter.second->input_frame(userid, frame.frameid(), frame);
                break;
            }
            if (iter.second->game_start && iter.second->m_mapSpectater.find(userid) != iter.second->m_mapSpectater.end()) {
                iter.second->input_frame_spectater(userid, frame.frameid(), frame);
                break;
            }
        }
    }
    void reqPingWs(LONG token, int protocol, const std::string& real_data) {
        pb_common::data_ping ping;
        if (!ping.ParseFromString(real_data)) { return; }
        // ping 可能先于输入帧到达，这里也建立 userid -> WS 连接 token 的绑定
        bind_ws_udp_client(ping.userid(), token);
        pb_common::data_pong pong;
        pong.set_userid(ping.userid());
        send_tcp_channel(token, pb_common::protocol_code::protocol_pong, ping.SerializeAsString());
    }
    void reqPing(const std::string& data, const udp::endpoint& ed, LONG wsToken) {
        pb_common::data_ping ping;
        if (!ping.ParseFromString(data)) { return; }
        pb_common::data_pong pong;
        pong.set_userid(ping.userid());
        // 原生 UDP：ping 往往先于第一帧到达，必须在这里记录 endpoint，pong 才发得回去
        bind_udp_client(ping.userid(), ed, wsToken);
        send_udp_channel(ping.userid(), pb_common::protocol_code::protocol_pong, ping.ByteSizeLong(), ping.SerializeAsString());
    }

    enum {
        WEB_TEST_REQUEST = 990001,
        WEB_TEST_RESPONSE = 990002,
    };
    void reqTEST(LONG token, int protocol, const std::string& real_data) {
        std::string reply = "web-test-ok:" + real_data;
        printf("[web-test] token=%ld protocol=%d body=%s\n", (long)token, protocol, real_data.c_str());
        send_tcp_channel(token, WEB_TEST_RESPONSE, reply);
    }

    gameserver(std::string strIp, int tcp_port, short udp_port, std::shared_ptr<asio::io_service> io,
        assistserver::session_token_allocator_ptr tokens, int ws_tcp_port = 8898) : m_nIncrRoomId(1),
        tcp_server(io, strIp, tcp_port, std::bind(&gameserver::handle_tcp_data, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3), std::bind(&gameserver::tcp_session_close, this, std::placeholders::_1), tokens),
        udp_server(*io, udp_port, std::bind(&gameserver::handle_udp_data, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3))
    {
        m_pRedisPool = RedisPool::create("127.0.0.1", 6379, "");
        m_pRedisPool->initConnection(3);
        m_pLogicThread = std::make_unique<std::thread>([=]() {
            auto playercount = room_player_count;
            auto delta = 0;
            auto tick = getMs();
            auto fps = 1000 / 15;
            while (true) {
                auto now = getMs();
                delta += (now - tick);
                tick = now;
                while(delta >= fps)
                {
                    delta -= fps;
                    std::lock_guard<std::mutex> lk(lock_room);
                    for (auto& iter : m_mapRoom) {
                        if (iter.second->all_ready || iter.second->m_mapPlayer.size() < playercount) {
                            continue;
                        }
                        iter.second->all_ready = true;
                        for (auto& it : iter.second->m_mapPlayer) {
                            if (it.second->m_state != 1) {
                                iter.second->all_ready = false;
                                break;
                            }
                        }
                    }
                    for (auto& iter : m_mapRoom) {
                        if (iter.second->all_ready) {
                            iter.second->start_game(this, playercount);
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::microseconds(1));
            }
        });

        register_tcp_callback(pb_common::protocol_code::protocol_register, std::bind(&gameserver::reqRegister, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        register_tcp_callback(pb_common::protocol_code::protocol_login, std::bind(&gameserver::reqLogin, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        register_tcp_callback(pb_common::protocol_code::protocol_join_room, std::bind(&gameserver::reqJoinRoom, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        register_tcp_callback(pb_common::protocol_code::protocol_ready, std::bind(&gameserver::reqReady, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        register_tcp_callback(pb_common::protocol_code::protocol_leave_room, std::bind(&gameserver::reqLeaveRoom, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        register_tcp_callback(pb_common::protocol_code::protocol_repair_frames, std::bind(&gameserver::reqRepairFrames, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        register_tcp_callback(pb_common::protocol_code::protocol_sync_verify, std::bind(&gameserver::reqSyncVerify, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        register_udp_callback(pb_common::protocol_code::protocol_frame, std::bind(&gameserver::reqFrame, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        register_udp_callback(pb_common::protocol_code::protocol_ping, std::bind(&gameserver::reqPing, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        // Web/NetPlugin 联调：原样回显 data_str，客户端用 990002 校验往返。
        register_tcp_callback(WEB_TEST_REQUEST, std::bind(&gameserver::reqTEST, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));

        // 回调全部注册完之后再启动 WebSocket 服务，避免握手早于回调注册
        start_websocket_servers(strIp, ws_tcp_port);
    }

    // WebSocket 服务：
    //   ws_tcp_port : 对应客户端 SocketWS/cc.NetClient 的 TCP 通道（4 字节长度头 + data_head）
    //   Web UDP 复用该通道，由 handle_tcp_data 转发到 UDP 回调
    void start_websocket_servers(const std::string& strIp, int ws_tcp_port)
    {
        if (ws_tcp_port > 0) {
            m_pWsTcpServer = std::make_unique<ws_server>(
                m_pContext, strIp, ws_tcp_port,
                std::bind(&gameserver::handle_ws_data, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3),
                std::bind(&gameserver::tcp_session_close, this, std::placeholders::_1),
                m_pTokenAllocator);
            register_ws_callback(pb_common::protocol_code::protocol_register, std::bind(&gameserver::reqRegister, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(pb_common::protocol_code::protocol_login, std::bind(&gameserver::reqLogin, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(pb_common::protocol_code::protocol_join_room, std::bind(&gameserver::reqJoinRoom, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(pb_common::protocol_code::protocol_ready, std::bind(&gameserver::reqReady, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(pb_common::protocol_code::protocol_leave_room, std::bind(&gameserver::reqLeaveRoom, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(pb_common::protocol_code::protocol_repair_frames, std::bind(&gameserver::reqRepairFrames, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(pb_common::protocol_code::protocol_sync_verify, std::bind(&gameserver::reqSyncVerify, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(pb_common::protocol_code::protocol_frame, std::bind(&gameserver::reqFrameWs, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(pb_common::protocol_code::protocol_ping, std::bind(&gameserver::reqPingWs, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
            register_ws_callback(WEB_TEST_REQUEST, std::bind(&gameserver::reqTEST, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        }
    }

    // TCP 通道（原生 TCP 或 WebSocket TCP 通道）统一回包入口
    void send_tcp_channel(LONG token, int protocol, const std::string& data)
    {
        if (m_pWsTcpServer && m_pWsTcpServer->has_session(token)) {
            m_pWsTcpServer->ws_send(token, protocol, data);
            return;
        }
        tcp_server::tcp_send(token, protocol, data);
    }

    // UDP 通道（原生 UDP 或 WebSocket UDP 通道）统一回包入口
    void send_udp_channel(int userid, int protocol, int len, const std::string& data)
    {
        LONG wsToken = 0;
        {
            std::lock_guard<std::mutex> lk(lock_udp_binding);
            auto iter = m_mapUserIdWsUdpToken.find(userid);
            if (iter != m_mapUserIdWsUdpToken.end()) {
                wsToken = iter->second;
            }
        }
        if (wsToken > 0) {
            send_tcp_channel(wsToken, protocol, data);
            return;
        }
        udp_server::udp_send(userid, protocol, len, data);
    }

    // 记录 userid 对应的 UDP/WebSocket UDP 通道（同一 userid 只保留一种）
    void bind_udp_client(int userid, const udp::endpoint& ed, LONG wsToken)
    {
        if (wsToken > 0) {
            bind_ws_udp_client(userid, wsToken);
            return;
        }
        update_udp_session(userid, ed);
        std::lock_guard<std::mutex> lk(lock_udp_binding);
        m_mapUserIdWsUdpToken.erase(userid);
    }

    void bind_ws_udp_client(int userid, LONG wsToken)
    {
        std::lock_guard<std::mutex> lk(lock_udp_binding);
        m_mapUserIdWsUdpToken[userid] = wsToken;
    }

    void tcp_session_close(LONG token)
    {
        int userid = -1;
        {
            std::lock_guard<std::mutex> lk(lock_token);
            if (m_mapTokenUserId.find(token) != m_mapTokenUserId.end()) {
                userid = m_mapTokenUserId[token];
                m_mapTokenUserId.erase(token);
            }
        }
        // WebSocket UDP 通道的连接断开时，清掉它绑定的 userid（避免继续往已关闭的连接推帧）
        {
            std::lock_guard<std::mutex> lk(lock_udp_binding);
            auto iter = m_mapUserIdWsUdpToken.begin();
            while (iter != m_mapUserIdWsUdpToken.end()) {
                if (iter->second == token) {
                    iter = m_mapUserIdWsUdpToken.erase(iter);
                }
                else {
                    ++iter;
                }
            }
        }
        if (-1 == userid) { return; }
        {
            std::lock_guard<std::mutex> lk(lock_room);
            auto iter = m_mapRoom.begin();
            while (iter != m_mapRoom.end()) {
                auto& players = iter->second->m_mapPlayer;
                if (players.find(userid) != players.end()) {
                    players[userid]->m_close = 1;
                    /*pb_common::data_tcp_close rsp;
                    rsp.set_userid(userid);
                    rsp.set_token(token);
                    for (auto& it : players) {
                        send_tcp_channel(it.second->m_token, pb_common::protocol_code::protocol_tcp_close, rsp.SerializeAsString());
                    }
                    players.erase(userid);*/
                }
                bool remove = true;
                for (const auto& iter : players) {
                    if (0 == iter.second->m_close) {
                        remove = false;
                        break;
                    }
                }
                if (remove) {
                    players.clear();
                    iter = m_mapRoom.erase(iter);
                }
                else {
                    iter++;
                }
                /*if (players.size() <= 0) {
                    iter = m_mapRoom.erase(iter);
                }
                else {
                    iter++;
                }*/
            }
        }
    }

    void handle_tcp_data(LONG token, int protocol, const std::string& real_data)
    {
        // WebSocket 已有独立的 handle_ws_data；这里只剩原生 TCP 通道。
        // 原生 UDP 语义的 protocol_frame/protocol_ping 不应经 TCP 到达，
        // 以前把它们转给 UDP 回调会用空 endpoint 覆盖已绑定的 UDP 地址。
        if (m_tcpProtocalCallback.find(protocol) != m_tcpProtocalCallback.end()) {
            m_tcpProtocalCallback[protocol](token, protocol, real_data);
        }
    }

    void handle_udp_data(const std::string& data, const udp::endpoint& ed, LONG wsToken)
    {
        pb_common::data_head head;
        if (!head.ParsePartialFromString(data)) { return; }
        int protocol = head.protocol_code();
        if (m_udpProtocalCallback.find(protocol) != m_udpProtocalCallback.end()) {
            m_udpProtocalCallback[protocol](head.data_str(), ed, wsToken);
        }
    }

    void handle_ws_data(LONG token, int protocol, const std::string& real_data)
    {
        if (m_wsProtocalCallback.find(protocol) != m_wsProtocalCallback.end()) {
            m_wsProtocalCallback[protocol](token, protocol, real_data);
        }
    }

    void register_tcp_callback(int id, std::function<void(LONG, int, const std::string&)> cb)
    {
        m_tcpProtocalCallback.insert(std::make_pair(id, cb));
    }

    void register_ws_callback(int id, std::function<void(LONG, int, const std::string&)> cb)
    {
        m_wsProtocalCallback.insert(std::make_pair(id, cb));
    }

    void register_udp_callback(int id, std::function<void(const std::string&, const udp::endpoint&, LONG)> cb)
    {
        m_udpProtocalCallback.insert(std::make_pair(id, cb));
    }

public:
    std::unique_ptr<std::thread> m_pLogicThread;
    RedisPool* m_pRedisPool;
    std::mutex lock_room;
    int m_nIncrRoomId;
    std::map<int, std::shared_ptr<gameroom>> m_mapRoom;
    std::map<int, std::function<void(LONG, int, const std::string&)>> m_tcpProtocalCallback;
    std::map<int, std::function<void(LONG, int, const std::string&)>> m_wsProtocalCallback;
    std::map<int, std::function<void(const std::string&, const udp::endpoint&, LONG)>> m_udpProtocalCallback;
    std::mutex lock_token;
    std::map<LONG, int> m_mapTokenUserId;

    // WebSocket 传输层
    std::unique_ptr<ws_server> m_pWsTcpServer;
    std::mutex lock_udp_binding;
    std::map<int, LONG> m_mapUserIdWsUdpToken;
};

void gameroom::start_game(gameserver* pServer, int playercount) {
    if (!pServer) { return; }
    if (!game_start) {
        game_start = true;
        pb_common::data_begin begin;
        tTimeSeed = (uint32_t)time(nullptr);
        begin.set_rand_seed(tTimeSeed);
        for (auto& iter : m_mapPlayer) {
            auto playerinfo = begin.add_playerinfos();
            auto player = iter.second.get();
            if (playerinfo && player) {
                playerinfo->set_userid(iter.second.get()->m_userid);
                playerinfo->set_index(iter.second.get()->m_index);
            }
            else {
                game_start = false;
                break;
            }
        }
        for (auto& iter : m_mapPlayer) {
            pServer->send_tcp_channel(iter.second->m_token, pb_common::protocol_code::protocol_begin, begin.SerializeAsString());
        }
        printf("[room] game start, begin sent to %zu player(s)\n", m_mapPlayer.size());
    }
    if (game_start) {
        std::lock_guard<std::mutex> lk(lock_frames);
        if (frame_sync.size() < playercount) { return; }
        int frameid = currentFrame++;
        for (auto& itPlayer : m_mapPlayer) {
            int userid = itPlayer.second->m_userid;
            pb_common::data_frames frames;
            auto begin_frame = frame_sync[userid] < 0 ? 0 : frame_sync[userid];
            pack_frames(begin_frame, frameid, frames);
            bool pkLoss = (rand() % 5) == 0 && false;
            if (!pkLoss) {
                // 按 userid 绑定的通道发送：原生 UDP -> endpoint，Web -> 对应的 WS 连接
                pServer->send_udp_channel(userid, pb_common::protocol_code::protocol_frame, frames.ByteSizeLong(), frames.SerializeAsString());
            }
        }
        for (auto& iterSpectater : m_mapSpectater) {
            if (iterSpectater.second->m_state != 0) {
                pb_common::data_frames frames;
                int userid = iterSpectater.second->m_userid;
                auto begin_frame = frame_sync_spectater[userid] < 0 ? 0 : frame_sync_spectater[userid];
                if (frameid - begin_frame > 100) { frameid = begin_frame + 100; }
                pack_frames(begin_frame, frameid, frames);
                bool pkLoss = (rand() % 5) == 0 && false;
                if (!pkLoss) {
                    pServer->send_udp_channel(userid, pb_common::protocol_code::protocol_frame, frames.ByteSizeLong(), frames.SerializeAsString());
                }
            }
        }
    }
}

void gameroom::pack_frames(int begin_frame, int frameid, pb_common::data_frames& frames) {
    for (auto i = begin_frame + 1; i <= frameid; ++i) {
        auto frame = frames.add_frames();
        frame->set_frameid(i);
        if (frames_.find(i) != frames_.end()) {
            for (auto& iter : frames_[i]) {
                auto user_frame = frame->add_frames();
                if (user_frame) {
                    for (auto& it : iter.second) {
                        user_frame->set_userid(iter.first);
                        user_frame->set_frameid(it.first);
                        for (auto& itIn : it.second.opecode()) {
                            auto opecode = user_frame->add_opecode();
                            if (opecode) {
                                opecode->set_opetype(itIn.opetype());
                                opecode->set_opestring(itIn.opestring());
                            }
                        }
                    }
                }
            }
        }
    }
}

void gameroom::broadcast_frames(gameserver* pServer, std::shared_ptr<gameplayer>& player, int frameid, LONG token, int flag) {
    int userid = player->m_userid;
    pb_common::data_repair_frames_response repaire_frames;
    repaire_frames.set_flag(flag);
    auto& frames = *repaire_frames.mutable_frames();
    std::lock_guard<std::mutex> lk(lock_frames);
    auto begin_frame = frame_sync[userid] < 0 ? 0 : frame_sync[userid];
    if (flag != 0) {
        begin_frame = 0;
    }
    pack_frames(begin_frame, frameid, frames);
    bool pkLoss = (rand() % 5) == 0 && false;
    if (!pkLoss) {
        pServer->send_tcp_channel(token, pb_common::protocol_code::protocol_repair_frames_response, repaire_frames.SerializeAsString());
    }
}

static void print_usage(const char* exe){
    printf("usage: %s [--ip 127.0.0.1] [--tcp 8888] [--udp 8889] [--ws 8898] [--daemon]\n", exe);
    printf("  --ip      bind ip (default 127.0.0.1)\n");
    printf("  --tcp     legacy TCP port   (default 8888)\n");
    printf("  --udp     legacy UDP port   (default 8889)\n");
    printf("  --ws      WebSocket port for the TCP channel  (default 8898, 0 = disable)\n");
    printf("  --daemon  do not wait for Enter (run until killed)\n");
}

int main(int argc, char** argv)
{
#ifdef _DEBUG
    // MSVC 调试版 STL 断言默认只写 OutputDebugString，重定向到 stderr 便于定位
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif

    // 任何线程里的未捕获异常都会走这里，便于定位“进程突然消失”的问题
    std::set_terminate([]() {
        fprintf(stderr, "[fatal] std::terminate called\n");
        if (auto current = std::current_exception()) {
            try {
                std::rethrow_exception(current);
            }
            catch (const std::exception& ex) {
                fprintf(stderr, "[fatal] uncaught exception: %s\n", ex.what());
            }
            catch (...) {
                fprintf(stderr, "[fatal] uncaught non-std exception\n");
            }
        }
        fflush(stderr);
        std::abort();
    });

    GOOGLE_PROTOBUF_VERIFY_VERSION;

    // 服务端日志立即输出，便于重定向到文件或作为后台服务时实时查看
    // （注意：UCRT 下 _IOLBF + 0 大小会在启动时崩溃，这里用无缓冲模式）
    setvbuf(stdout, nullptr, _IONBF, 0);

    std::string strIp = "127.0.0.1";
    int tcp_port = 8888;
    int udp_port = 8889;
    int ws_port = 8898;
    bool daemon = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto take_int = [&](int& out) {
            if (i + 1 >= argc) {
                throw std::runtime_error("missing value for " + arg);
            }
            out = std::atoi(argv[++i]);
        };
        if (arg == "--ip") {
            if (i + 1 >= argc) {
                throw std::runtime_error("missing value for --ip");
            }
            strIp = argv[++i];
        }
        else if (arg == "--tcp") { take_int(tcp_port); }
        else if (arg == "--udp") { take_int(udp_port); }
        else if (arg == "--ws") { take_int(ws_port); }
        else if (arg == "--daemon") { daemon = true; }
        else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
        else {
            printf("unknown argument: %s\n", arg.c_str());
            print_usage(argv[0]);
            return 2;
        }
    }

    try {
        std::shared_ptr<asio::io_service> io_service = std::make_shared<asio::io_service>();
        // tcp_server / ws_server 共用同一个 token 分配器，保证回包时能唯一路由到对应连接
        auto tokenAllocator = std::make_shared<assistserver::session_token_allocator>();
        gameserver s(strIp, tcp_port, static_cast<short>(udp_port), io_service, tokenAllocator,
            ws_port);
        printf("assistserver started: tcp=%d udp=%d ws(tcp channel)=%d, press Enter to exit...\n",
            tcp_port, udp_port, ws_port);
        if (daemon) {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::hours(1));
            }
        }
        auto ch = getchar();
        (void)ch;
    }
    catch (std::exception& e) {
        std::cerr << "Exception: " << e.what() << "\n";
    }

    google::protobuf::ShutdownProtobufLibrary();
    return 0;
}
