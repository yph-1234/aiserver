#include"../include/session/SessionManager.h"
#include <iomanip>
#include <iostream>
#include <sstream>

namespace http
{
namespace session
{

// 初始化会话管理器，设置会话存储对象和随机数生成器
SessionManager::SessionManager(std::unique_ptr<SessionStorage> storage)
    : storage_(std::move(storage)) 
    , rng_(std::random_device{}()) // 初始化随机数生成器，用于生成随机的会话ID
{}

// 从请求中获取或创建会话，也就是说，如果请求中包含会话ID，则从存储中加载会话，否则创建一个新的会话
std::shared_ptr<Session> SessionManager::getSession(const HttpRequest& req, HttpResponse* resp)
{   
    std::string sessionId = getSessionIdFromCookie(req);
    
    std::shared_ptr<Session> session;//创建一个session

    if (!sessionId.empty())
    {
        session = storage_->load(sessionId);
    }

    if (!session || session->isExpired())//session为空或过期
    {
        sessionId = generateSessionId();//新建sessionid
        session = std::make_shared<Session>(sessionId, this);
        setSessionCookie(sessionId, resp);//在响应头中添加
    }
    else 
    {
        session->setManager(this); // 为现有会话设置管理器
    }

    session->refresh();//更新过期时间
    storage_->save(session);  // 把sessionid和对应的session保存在map中 这里可能有问题，需要确保正确保存会话
    return session;
}

// 生成唯一的会话标识符，确保会话的唯一性和安全性
std::string SessionManager::generateSessionId()
{
    std::lock_guard<std::mutex> lock(rngMutex_);
    std::stringstream ss;
    std::uniform_int_distribution<> dist(0, 15);//随机生成0-15的数

    // 生成32个字符的会话ID，每个字符是一个十六进制数字
    for (int i = 0; i < 32; ++i)
    {
        ss << std::hex << dist(rng_);//转成16进制数
    }
    return ss.str();
}

void SessionManager::destroySession(const std::string& sessionId)
{
    storage_->remove(sessionId);
}

void SessionManager::cleanExpiredSessions()
{
    // 注意：这个实现依赖于具体的存储实现
    // 对于内存存储，可以在加载时检查是否过期
    // 对于其他存储的实现，可能需要定期清理过期会话
}

std::string SessionManager::getSessionIdFromCookie(const HttpRequest& req)
{
    std::string sessionId;
    std::string cookie = req.getHeader("Cookie");

    if (!cookie.empty())//如果cookie值非空
    {
        size_t pos = cookie.find("sessionId=");//找到sessionId=的开头位置
        if (pos != std::string::npos)//如果找到
        {
            pos += 10; // 跳过"sessionId="
            size_t end = cookie.find(';', pos);//从pos开始找；
            if (end != std::string::npos)//如果找到
            {
                sessionId = cookie.substr(pos, end - pos);
            }
            else
            {
                sessionId = cookie.substr(pos);//没有；就读取到结尾
            }
        }
    }
    
    return sessionId;
}

void SessionManager::setSessionCookie(const std::string& sessionId, HttpResponse* resp)
{
    // 设置会话ID到响应头中，作为Cookie
    std::string cookie = "sessionId=" + sessionId + "; Path=/; HttpOnly";
    resp->addHeader("Set-Cookie", cookie);//添加到响应头中
}

} // namespace session
} // namespace http