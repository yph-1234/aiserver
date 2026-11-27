#include "../include/session/SessionStorage.h"
#include <iostream>

namespace http
{

namespace session
{

void MemorySessionStorage::save(std::shared_ptr<Session> session)
{
    std::lock_guard<std::mutex> lock(mutex_);
    sessions_[session->getId()] = session;
}

// 通过会话ID从存储中加载会话
std::shared_ptr<Session> MemorySessionStorage::load(const std::string& sessionId)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(sessionId);//先在map容器中找对应的session
    if (it != sessions_.end())
    {
        //找到了且没有过期，拿到对应的session
        if (!it->second->isExpired())
        {
            return it->second;
        }
        else
        {
            // 如果会话已过期，则从存储中移除
            sessions_.erase(it);
        }
    }

    // 如果会话不存在或已过期，则返回nullptr
    return nullptr;
}

// 通过会话ID从存储中移除会话
void MemorySessionStorage::remove(const std::string& sessionId)
{
    std::lock_guard<std::mutex> lock(mutex_);
    sessions_.erase(sessionId);//map中清除
}

} // namespace session
} // namespace http