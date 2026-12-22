#include <network/def.hpp>
#include <user/UserManager.hpp>

UserManager::UserManager() : m_status(true) {}

UserManager::~UserManager() { teminate(); }

std::optional<std::shared_ptr<Session>>
UserManager::getSession(const std::string &uuid) {

  typename ContainerType::const_accessor accessor;
  if (m_uuid2Session.find(accessor, uuid)) {
    return accessor->second;
  }
  return std::nullopt;
}

bool UserManager::requestLogout(const std::shared_ptr<Session> &session) {
  const auto &uuid = session->get_user_uuid();
  if (!moveUserToTerminationZone(uuid))
    return false;
  if (!removeUsrSession(uuid, session->get_session_id()))
    return false;
  session->sendOfflineMessage();
  return true;
}

bool UserManager::removeUsrSession(const std::string &uuid) {

  typename ContainerType::accessor accessor;
  if (!m_waitingToBeClosed.find(accessor, uuid))
    return false;

  auto session = accessor->second;
  accessor.release();
  return removeUsrSession(uuid, session->get_session_id());
}

bool UserManager::removeUsrSession(const std::string &uuid,
                                   const std::string &session_id) {

  typename ContainerType::accessor accessor;
  if (!m_waitingToBeClosed.find(accessor, uuid))
    return false;

  auto session = accessor->second;
  if (session->get_session_id() != session_id) {
    spdlog::warn(
        "[{}] removeUsrSession called with mismatched session_id for UUID {}",
        ServerConfig::get_instance()->GrpcServerName, uuid);
    return false;
  }

  if (session->markAsDeferredTerminated([this, uuid, session_id]() {
        eraseWaitingSession(uuid, session_id);
      }))
    return true;

  // A socket error may have closed this session before registration.
  if (session->m_state == Session::SessionState::Terminated)
    m_waitingToBeClosed.erase(accessor);
  return false;
}

void UserManager::eraseWaitingSession(const std::string &uuid,
                                      const std::string &session_id) {
  typename ContainerType::accessor erase_accessor;
  if (m_waitingToBeClosed.find(erase_accessor, uuid) &&
      erase_accessor->second->get_session_id() == session_id) {
    m_waitingToBeClosed.erase(erase_accessor);
  }
}

void UserManager::createUserSession(const std::string &uuid,
                                    std::shared_ptr<Session> session) {
  m_uuid2Session.insert(
      std::pair<std::string, std::shared_ptr<Session>>(uuid, session));
}

bool UserManager::moveUserToTerminationZone(const std::string &uuid) {

  typename ContainerType::accessor accessor;
  if (!m_uuid2Session.find(accessor, uuid))
    return false;

  typename ContainerType::accessor close_accessor;
  m_waitingToBeClosed.insert(close_accessor, uuid);
  close_accessor->second = std::move(accessor->second);
  m_uuid2Session.erase(accessor);
  return true;
}

void UserManager::teminate() {

  if (m_status) {
    std::vector<std::shared_ptr<Session>> to_be_terminated;

    // copy original session to a duplicate one
    UserManager::ContainerType &lists =
        UserManager::get_instance()->m_uuid2Session;

    for (auto &client : lists) {
      to_be_terminated.push_back(client.second);
      client.second->removeRedisCache(client.second->get_user_uuid(),
                                      client.second->get_session_id());
    }

    for (const auto &session : to_be_terminated) {
      requestLogout(session);
    }

    m_status = false;
  }
}
