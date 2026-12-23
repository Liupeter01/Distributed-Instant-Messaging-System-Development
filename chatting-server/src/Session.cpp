#include <boost/json.hpp>
#include <boost/json/object.hpp>
#include <boost/json/parse.hpp>
#include <config/ServerConfig.hpp>
#include <handler/SyncLogic.hpp>
#include <server/AsyncServer.hpp>
#include <server/Session.hpp>
#include <spdlog/spdlog.h>
#include <tools/tools.hpp>
#include <user/UserManager.hpp>
#include <utility>

/*store the current session id that this user belongs to*/
std::string Session::session_prefix = "session_";

/*store the server name that this user belongs to*/
std::string Session::server_prefix = "uuid_";

/*redis*/
std::string Session::redis_server_login = "redis_server";

Session::Session(boost::asio::io_context &_ioc, AsyncServer *my_gate)
    : s_closed(false), s_socket(_ioc), m_executor(_ioc.get_executor()),
      s_gate(my_gate), m_recv_buffer(std::make_unique<Recv>(
                           ByteOrderConverter{})) /*init header buffer init*/
{
  /*generate the session id*/
  this->s_session_id = tools::userTokenGenerator();
}

Session::~Session() {
  if (!s_closed) {
    s_closed = true;
  }
}

void Session::startSession() {
  try {
    boost::asio::async_read(
        s_socket,
        boost::asio::buffer(m_recv_buffer->get_header_base(),
                            m_recv_buffer->get_header_length()),
        std::bind(&Session::handle_header, this, shared_from_this(),
                  std::placeholders::_1, std::placeholders::_2));
  } catch (const std::exception &e) {
    spdlog::error("[{}] startSession {}",
                  ServerConfig::get_instance()->GrpcServerName, e.what());
  }
}

void Session::closeSession() {
  if (s_closed)
    return;

  if (s_socket.is_open()) {
    boost::system::error_code ec;
    s_socket.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
    s_socket.close(ec);
  }
}

void Session::terminateAndRemoveFromServer(const std::string &user_uuid) {
  UserManager::get_instance()->removeUsrSession(user_uuid);
}

void Session::terminateAndRemoveFromServer(
    const std::string &user_uuid, const std::string &expected_session_id) {
  s_gate->terminateConnection(user_uuid, expected_session_id);
}

void Session::removeRedisCache(const std::string &uuid,
                               const std::string &session_id) {
  /*we need to add distributed-lock here to remove session-id and user id*/
  RedisRAII raii;
  if (auto opt =
          raii->get()->acquire(uuid, 10, 10, redis::TimeUnit::Milliseconds);
      opt) {

    // Get user id which Current UUID Belongs to
    auto redis_user_id = raii->get()->checkValue(server_prefix + uuid);

    // Get Session id which Current UUID Belongs to
    auto redis_session_id = raii->get()->checkValue(session_prefix + uuid);

    if (redis_user_id.has_value() && redis_session_id.has_value()) {
      auto &r_user_id = *redis_user_id;
      auto &r_session_id = *redis_session_id;

      /*
       * If THERE IS NO other server already modify this value
       * THIS USER might already logined on other server, then skip this process
       */
      if (r_session_id == session_id) {
        // Remove the pair relation of server_[uuid]<->[WHICH SERVER]
        raii->get()->delPair(server_prefix + uuid);

        // Remove the pair relation of session_[uuid]<->[SESSION_NUMBER]
        raii->get()->delPair(session_prefix + uuid);
      }
    }

    raii->get()->release(uuid, opt.value());
  }
}

void Session::purgeRemoveConnection(std::shared_ptr<Session> session) {
  const auto previous = m_state.exchange(SessionState::Terminated);
  if (previous == SessionState::Terminated)
    return; // Closing the socket can also complete a pending read.

  closeSession();
  if (previous == SessionState::LogoutPending) {
    auto cleanup = std::move(m_finalSendCompleteHandler);
    cleanup();
  }

  try {
    removeRedisCache(session->get_user_uuid(), session->get_session_id());
    decrementConnection();
  } catch (const std::exception &e) {
    spdlog::error("Session {} cleanup failed: {}", s_session_id, e.what());
  }
}

void Session::sendMessage(ServiceType srv_type, const std::string &message,
                          std::shared_ptr<Session> self) {
  postWrite(srv_type, message, self, false);
}

void Session::postWrite(ServiceType type, std::string message,
                        const std::shared_ptr<Session> &self,
                        bool close_after_write) {
  const auto allowed =
      close_after_write ? SessionState::LogoutPending : SessionState::Alive;
  if (m_state.load() != allowed)
    return;

  try {
    PendingWrite write{std::make_unique<Send>(static_cast<uint16_t>(type),
                                              message,
                                              ByteOrderConverterReverse{}),
                       close_after_write};

    boost::asio::post(m_executor, [self, write = std::move(write)]() mutable {
      self->enqueueWrite(std::move(write));
    });
  } catch (const std::exception &e) {
    spdlog::error("[{}] Session::sendMessage {}",
                  ServerConfig::get_instance()->GrpcServerName, e.what());
    boost::asio::post(m_executor,
                      [self] { self->purgeRemoveConnection(self); });
  }
}

void Session::enqueueWrite(PendingWrite write) {
  // A send accepted before logout may reach the executor after the final frame.
  if (m_state == SessionState::Terminated ||
      (!m_send_queue.empty() && m_send_queue.back().close_after_write))
    return;

  try {
    m_send_queue.push_back(std::move(write));
  } catch (const std::exception &e) {
    spdlog::error("Session::enqueueWrite {}", e.what());
    purgeRemoveConnection(shared_from_this());
    return;
  }

  if (m_send_queue.size() == 1)
    writeNext();
}

void Session::writeNext() {
  auto self = shared_from_this();
  const auto &msg = m_send_queue.front().message;
  try {
    boost::asio::async_write(
        s_socket,
        boost::asio::buffer(msg->get_header_base(), msg->get_full_length()),
        [self](boost::system::error_code ec, std::size_t) {
          self->handle_write(self, ec);
        });
  } catch (const std::exception &e) {
    spdlog::error("Session::writeNext {}", e.what());
    m_send_queue.clear();
    purgeRemoveConnection(self);
  }
}

bool Session::isSessionTimeout(const std::time_t &now) const {
  return std::difftime(now, m_last_heartbeat) >
         static_cast<double>(ServerConfig::get_instance()->heart_beat_timeout);
}

void Session::updateLastHeartBeat() { m_last_heartbeat = std::time(nullptr); }

void Session::handle_write(std::shared_ptr<Session> session,
                           boost::system::error_code ec) {
  if (ec) {
    spdlog::warn("[{}] Client Session {} UUID {} Exit Anomaly! "
                 "Error message {}",
                 ServerConfig::get_instance()->GrpcServerName,
                 session->s_session_id, session->s_uuid, ec.message());
  }

  const bool close_after_write = m_send_queue.front().close_after_write;
  m_send_queue.pop_front();

  if (ec || close_after_write || m_state == SessionState::Terminated) {
    m_send_queue.clear();
    purgeRemoveConnection(session);
    return;
  }

  if (!m_send_queue.empty())
    writeNext();
}

void Session::handle_header(std::shared_ptr<Session> session,
                            boost::system::error_code ec,
                            std::size_t bytes_transferred) {
  try {
    /*error occured*/
    if (ec) {
      spdlog::warn("[{}] Client Session {} UUID {} Header Error! Exit Due To "
                   "Header Error "
                   ", Error message {}",
                   ServerConfig::get_instance()->GrpcServerName,
                   session->s_session_id, session->s_uuid, ec.message());

      purgeRemoveConnection(session);
      return;
    }

    /*update remainning data to acquire*/
    m_recv_buffer->update_pointer_pos(bytes_transferred);

    /*current, we didn't get the full size of the header*/
    if (m_recv_buffer->check_header_remaining()) {
      spdlog::warn(
          "[{}] Client Session {} UUID {} Header Error! Exit Due To Transfer "
          "Issue, Only {} Bytes Received!",
          ServerConfig::get_instance()->GrpcServerName, session->s_session_id,
          session->s_uuid, bytes_transferred);

      purgeRemoveConnection(session);
      return;
    }

    /*
     * get msg_id and msg_length
     * and change the network sequence and convert network ----> host
     */
    std::optional<uint16_t> id = m_recv_buffer->get_id();
    if (!id.has_value()) {
      spdlog::warn("[{}] Client Session {} UUID {} Header Error! Invalid ID!",
                   ServerConfig::get_instance()->GrpcServerName,
                   session->s_session_id, session->s_uuid);

      purgeRemoveConnection(session);
      return;
    }

    uint16_t msg_id = id.value();
    if (msg_id >= static_cast<uint16_t>(ServiceType::SERVICE_UNKNOWN)) {
      spdlog::warn(
          "[{}] Client Session {} UUID {} Header Error! Exit Due To Invalid "
          "Service ID {}",
          ServerConfig::get_instance()->GrpcServerName, session->s_session_id,
          session->s_uuid, msg_id);

      purgeRemoveConnection(session);
      return;
    }

    std::optional<uint16_t> length = m_recv_buffer->get_length();
    if (!length.has_value()) {
      spdlog::warn(
          "[{}] Client Session {} UUID {} Header Error! Invalid Length! ",
          ServerConfig::get_instance()->GrpcServerName, session->s_session_id,
          session->s_uuid);

      purgeRemoveConnection(session);
      return;
    }

    uint16_t msg_length = length.value();

    if (msg_length > MAX_LENGTH) {
      spdlog::warn(
          "[{}] Client Session {} UUID {} Header Error! Due To Invalid Data "
          "Length, {} Bytes Received!",
          ServerConfig::get_instance()->GrpcServerName, session->s_session_id,
          session->s_uuid, msg_length);

      purgeRemoveConnection(session);
      return;
    }

    /*update heart beat*/
    updateLastHeartBeat();

    /*for the safty, we have to reset the MsgNode first to prevent memory leak*/
    boost::asio::async_read(
        session->s_socket,
        boost::asio::buffer(m_recv_buffer->get_body_base(), msg_length),
        std::bind(&Session::handle_msgbody, this, session,
                  std::placeholders::_1, std::placeholders::_2));

  } catch (const std::exception &e) {
    spdlog::error("[{}] handle_header {}",
                  ServerConfig::get_instance()->GrpcServerName, e.what());
  }
}

void Session::handle_msgbody(std::shared_ptr<Session> session,
                             boost::system::error_code ec,
                             std::size_t bytes_transferred) {
  try {
    /*error occured*/
    if (ec) {

      spdlog::warn(
          "[{}] Client Session {} UUID {} Exit Anomaly! Error message {}",
          ServerConfig::get_instance()->GrpcServerName, session->s_session_id,
          session->s_uuid, ec.message());

      purgeRemoveConnection(session);
      return;
    }

    /*update remainning data to acquire*/
    m_recv_buffer->update_pointer_pos(bytes_transferred);

    /*data is not fully received*/
    if (m_recv_buffer->check_body_remaining()) {
      spdlog::warn("[{}] Client Session {} UUID {} Exit Anomaly! Body Not "
                   "Fully Recevied!",
                   ServerConfig::get_instance()->GrpcServerName,
                   session->s_session_id, session->s_uuid);

      purgeRemoveConnection(session);
      return;
    }

    /*update heart beat*/
    updateLastHeartBeat();

    /*release owner ship of the data, you must release in another unique_ptr*/
    RecvPtr recv(m_recv_buffer.release());

    /*send the received data to SyncLogic to process it */
    SyncLogic::get_instance()->commit(std::make_pair(session, std::move(recv)));

    /*
     * if handle_msgbody is finished, then go back to header reader
     * Warning: m_header has already been init(cleared)
     * RecvNode<std::string>: only create a Header
     */
    m_recv_buffer.reset(new Recv(ByteOrderConverter{}));

    boost::asio::async_read(
        session->s_socket,
        boost::asio::buffer(m_recv_buffer->get_header_base(),
                            m_recv_buffer->get_header_length()),
        std::bind(&Session::handle_header, this, session, std::placeholders::_1,
                  std::placeholders::_2));
  } catch (const std::exception &e) {
    spdlog::error("[{}] handle_msgbody {}",
                  ServerConfig::get_instance()->GrpcServerName, e.what());
  }
}

const std::string &Session::get_user_uuid() const { return s_uuid; }

const std::string &Session::get_session_id() const { return s_session_id; }

bool Session::markAsDeferredTerminated(std::function<void()> &&callable) {
  // UserManager serializes registration with its waiting-map accessor.
  if (m_state.load() != SessionState::Alive)
    return false;

  m_finalSendCompleteHandler = std::move(callable);
  auto expected = SessionState::Alive;
  return m_state.compare_exchange_strong(expected, SessionState::LogoutPending);
}

void Session::sendOfflineMessage() {
  boost::json::object logout;

  logout["error"] = static_cast<std::size_t>(ServiceStatus::SERVICE_SUCCESS);
  logout["uuid"] = get_user_uuid();

  postWrite(ServiceType::SERVICE_LOGOUTRESPONSE, boost::json::serialize(logout),
            shared_from_this(), true);
}

void Session::decrementConnection() {
  RedisRAII raii;

  auto get_distributed_lock =
      raii->get()->acquire(ServerConfig::get_instance()->GrpcServerName, 10, 10,
                           redis::TimeUnit::Milliseconds);

  if (!get_distributed_lock.has_value()) {
    spdlog::error(
        "[{}] Acquire Distributed-Lock In DecrementConnection Failed!",
        ServerConfig::get_instance()->GrpcServerName);
    return;
  }

  spdlog::info(
      "[{}] Acquire Distributed-Lock In DecrementConnection Successful!",
      ServerConfig::get_instance()->GrpcServerName);

  /*try to acquire value from redis*/
  std::optional<std::string> counter = raii->get()->getValueFromHash(
      redis_server_login, ServerConfig::get_instance()->GrpcServerName);

  std::size_t new_number(0);

  /* redis has this value then read it from redis*/
  if (counter.has_value()) {
    new_number = tools::string_to_value<std::size_t>(counter.value()).value();
  }

  // new_number != 0
  if (new_number > 0) {
    /*decerment and set value to hash by using HSET*/
    if (!raii->get()->setValue2Hash(
            redis_server_login, ServerConfig::get_instance()->GrpcServerName,
            std::to_string(--new_number))) {

      spdlog::error("[{}] Client Number Can Not Be Written To Redis Cache! "
                    "Error Occured!",
                    ServerConfig::get_instance()->GrpcServerName);
    }
  }

  // release lock
  raii->get()->release(ServerConfig::get_instance()->GrpcServerName,
                       get_distributed_lock.value());

  /*store this user belonged server into redis*/
  spdlog::info("[{}] Now {} Client Has Connected To Current Server",
               ServerConfig::get_instance()->GrpcServerName, new_number);
}
