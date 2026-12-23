#pragma once
#ifndef _SESSION_HPP_
#define _SESSION_HPP_
#include <atomic>
#include <boost/asio.hpp>
#include <buffer/MsgNode.hpp>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <network/def.hpp>

class AsyncServer;
class SyncLogic;
class UserManager;
class RequestHandlerNode;

class Session : public std::enable_shared_from_this<Session> {
  friend class AsyncServer;
  friend class SyncLogic;
  friend class UserManager;
  friend class RequestHandlerNode;

  using Recv = RecvNode<std::string, ByteOrderConverter>;
  using Send = SendNode<std::string, ByteOrderConverterReverse>;
  using RecvPtr = std::unique_ptr<Recv>;
  using SendPtr = std::unique_ptr<Send>;

  struct PendingWrite {
    SendPtr message;
    bool close_after_write = false;
  };

public:
  Session(boost::asio::io_context &_ioc, AsyncServer *my_gate);
  ~Session();

public:
  void startSession();
  void closeSession();
  void setUUID(const std::string &uuid) { s_uuid = uuid; }
  void sendMessage(ServiceType srv_type, const std::string &message,
                   std::shared_ptr<Session> self);
  [[nodiscard]] bool isSessionTimeout(const std::time_t &now) const;
  void updateLastHeartBeat();
  const std::string &get_user_uuid() const { return s_uuid; }
  const std::string &get_session_id() const { return s_session_id; }

protected:
  /*handling sending event*/
  void handle_write(std::shared_ptr<Session> session,
                    boost::system::error_code ec);

  /*handling receive event!*/
  void handle_header(std::shared_ptr<Session> session,
                     boost::system::error_code ec,
                     std::size_t bytes_transferred);
  void handle_msgbody(std::shared_ptr<Session> session,
                      boost::system::error_code ec,
                      std::size_t bytes_transferred);

private:
  bool markAsDeferredTerminated(std::function<void()> &&callable);
  void sendOfflineMessage();
  void postWrite(ServiceType type, std::string message,
                 const std::shared_ptr<Session> &self, bool close_after_write);
  void enqueueWrite(PendingWrite write);
  void writeNext();

  void terminateAndRemoveFromServer(const std::string &user_uuid);
  void terminateAndRemoveFromServer(const std::string &user_uuid,
                                    const std::string &expected_session_id);

  void purgeRemoveConnection(std::shared_ptr<Session> session);

private:
  bool s_closed = false;

  enum class SessionState : uint8_t {
    Unkown,
    Alive, // online
    Kicked,
    LogoutPending, //
    Terminated
  };

  /*Session State flag*/
  std::atomic<SessionState> m_state = Session::SessionState::Alive;

  /*logout pending handler*/
  std::function<void()> m_finalSendCompleteHandler;

  /*store unique user id(uuid)*/
  std::string s_uuid;

  /*store unique session id*/
  std::string s_session_id;

  /*user's socket*/
  boost::asio::ip::tcp::socket s_socket;
  const boost::asio::io_context::executor_type m_executor;

  /*
   * the last time that this session recv data from client
   * we can not consider about boost::asio::steady_timer, because it's unsafe
   */
  std::atomic<std::time_t> m_last_heartbeat;

  /*pointing to the server it belongs to*/
  AsyncServer *s_gate;

  /*header and message recv buffer, after receiving header, m_header_status flag
   * will be set to true*/
  RecvPtr m_recv_buffer;

  // Only the socket's single I/O thread accesses this queue.
  // The front owns the active write until its completion handler runs.
  std::deque<PendingWrite> m_send_queue;
};

#endif
