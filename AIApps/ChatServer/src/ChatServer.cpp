#include "../include/handlers/ChatLoginHandler.h"
#include "../include/handlers/ChatRegisterHandler.h"
#include "../include/handlers/ChatLogoutHandler.h"
#include"../include/handlers/ChatHandler.h"
#include"../include/handlers/ChatEntryHandler.h"
#include"../include/handlers/ChatSendHandler.h"
#include"../include/handlers/AIMenuHandler.h"
#include"../include/handlers/AIUploadSendHandler.h"
#include"../include/handlers/AIUploadHandler.h"
#include"../include/handlers/ChatHistoryHandler.h"

#include"../include/handlers/ChatDeleteSessionHandler.h"
#include"../include/handlers/ChatCreateAndSendHandler.h"
#include"../include/handlers/ChatSessionsHandler.h"
#include"../include/handlers/ChatSpeechHandler.h"

#include "../include/ChatServer.h"
#include "../../../HttpServer/include/http/HttpRequest.h"
#include "../../../HttpServer/include/http/HttpResponse.h"
#include "../../../HttpServer/include/http/HttpServer.h"

#include <cstdlib>
#include <stdexcept>



using namespace http;

namespace {
// 读取一个必须配置的环境变量。
// 如果环境变量不存在，或者存在但值为空，则抛出异常。
// 适合用于密码、API Key 等不能使用默认值的敏感配置。
std::string requiredEnv(const char* name)
{
    const char* value = std::getenv(name);

    // value == nullptr：环境变量不存在
    // *value == '\0'：环境变量存在，但值为空
    if (value == nullptr || *value == '\0')
    {
        throw std::runtime_error(
            std::string("Missing required environment variable: ") + name
        );
    }

    // 将 C 风格字符串转换为 std::string 返回
    return value;
}

// 读取一个可选的环境变量。
// 如果环境变量不存在或为空，则返回传入的默认值。
// 适合用于数据库地址、用户名、数据库名等允许使用默认配置的项目。
std::string envOrDefault(const char* name, const char* defaultValue)
{
    const char* value = std::getenv(name);

    return (value == nullptr || *value == '\0')
        ? defaultValue   // 未配置时使用默认值
        : value;          // 已配置时使用环境变量的值
}
} // namespace


ChatServer::ChatServer(int port,
    const std::string& name,
    muduo::net::TcpServer::Option option)
    : httpServer_(port, name, option)
{
    initialize();
}

void ChatServer::initialize() {
    std::cout << "ChatServer initialize start  ! " << std::endl;
    http::MysqlUtil::init(
        envOrDefault("AISERVER_DB_HOST", "tcp://192.168.118.1:3307"),
        envOrDefault("AISERVER_DB_USER", "chatuser"),
        requiredEnv("AISERVER_DB_PASSWORD"),
        envOrDefault("AISERVER_DB_NAME", "chathttpserver"),
        100);

    // 初始化业务线程池（默认 8 个工作线程）
    businessPool_ = std::make_unique<http::utils::ThreadPool>(8);

    initializeSession();

    initializeMiddleware();

    initializeRouter();
}

void ChatServer::initChatMessage() {

    std::cout << "initChatMessage start ! " << std::endl;
    readDataFromMySQL();
    std::cout << "initChatMessage success ! " << std::endl;
}

void ChatServer::readDataFromMySQL() {


    std::string sql = "SELECT id, username,session_id, is_user, content, ts FROM chat_message ORDER BY ts ASC, id ASC";//ASC 按时间升序，时间相同则按 ID 升序

    try {
        auto res = mysqlUtil_.executeQuery(sql);

    while (res->next()) {//按行查询
        long long user_id = 0;
        std::string session_id ;  
        std::string username, content;
        long long ts = 0;
        int is_user = 1;

        try {
            user_id    = res->getInt64("id");//消息id       
            session_id = res->getString("session_id");//用户id  
            username   = res->getString("username");//用户名
            content    = res->getString("content");//消息内容
            ts         = res->getInt64("ts");//时间戳
            is_user    = res->getInt("is_user");//用户还是ai
        }
        catch (const std::exception& e) {
            std::cerr << "Failed to read row: " << e.what() << std::endl;
            continue;//这一行读取失败跳到下一行继续读取
        }

        auto& userSessions = chatInformation[user_id];//按用户取会话map

        std::shared_ptr<AIHelper> helper;
        auto itSession = userSessions.find(session_id);
        //按会话取helper，如果helper不存在，创建一个存入map
        if (itSession == userSessions.end()) {
            helper = std::make_shared<AIHelper>();
            userSessions[session_id] = helper;
        } else {
            helper = itSession->second;
        }
        
        //记录“这个用户有哪些会话”
        sessionsIdsMap[user_id].push_back(session_id);

        //恢复消息到 AIHelper
        helper->restoreMessage(content, ts);//把这条消息的内容和时间戳恢复进 AIHelper 的 messages 列表
    }

    std::cout << "readDataFromMySQL finished" << std::endl;
    }
    catch (const std::exception& e) {
        std::cerr << "MySQL query failed: " << e.what() << std::endl;
        return;
    }
}



void ChatServer::setThreadNum(int numThreads) {
    httpServer_.setThreadNum(numThreads);
}


void ChatServer::start() {
    httpServer_.start();
}

//初始化不同类型、路径的回调
void ChatServer::initializeRouter() {

    httpServer_.Get("/", std::make_shared<ChatEntryHandler>(this));
    httpServer_.Get("/entry", std::make_shared<ChatEntryHandler>(this));
    
    httpServer_.Post("/login", std::make_shared<ChatLoginHandler>(this));
    
    httpServer_.Post("/register", std::make_shared<ChatRegisterHandler>(this));
    
    httpServer_.Post("/user/logout", std::make_shared<ChatLogoutHandler>(this));

    httpServer_.Get("/chat", std::make_shared<ChatHandler>(this));

    httpServer_.Post("/chat/send", std::make_shared<ChatSendHandler>(this));
 
    httpServer_.Get("/menu", std::make_shared<AIMenuHandler>(this));
    
    httpServer_.Get("/upload", std::make_shared<AIUploadHandler>(this));
   
    httpServer_.Post("/upload/send", std::make_shared<AIUploadSendHandler>(this));
    
    httpServer_.Post("/chat/history", std::make_shared<ChatHistoryHandler>(this));
    httpServer_.Post("/chat/delete-session", std::make_shared<ChatDeleteSessionHandler>(this));
    
    httpServer_.Post("/chat/send-new-session", std::make_shared<ChatCreateAndSendHandler>(this));
    httpServer_.Get("/chat/sessions", std::make_shared<ChatSessionsHandler>(this));

    httpServer_.Post("/chat/tts", std::make_shared<ChatSpeechHandler>(this));
}

void ChatServer::initializeSession() {

    auto sessionStorage = std::make_unique<http::session::MemorySessionStorage>();

    auto sessionManager = std::make_unique<http::session::SessionManager>(std::move(sessionStorage));

    setSessionManager(std::move(sessionManager));
}

void ChatServer::initializeMiddleware() {

    auto corsMiddleware = std::make_shared<http::middleware::CorsMiddleware>();

    httpServer_.addMiddleware(corsMiddleware);
}


void ChatServer::packageResp(const std::string& version,
    http::HttpResponse::HttpStatusCode statusCode,
    const std::string& statusMsg,
    bool close,
    const std::string& contentType,
    int contentLen,
    const std::string& body,
    http::HttpResponse* resp)
{
    if (resp == nullptr)
    {
        LOG_ERROR << "Response pointer is null";
        return;
    }

    try
    {
        resp->setVersion(version);
        resp->setStatusCode(statusCode);
        resp->setStatusMessage(statusMsg);
        resp->setCloseConnection(close);
        resp->setContentType(contentType);
        resp->setContentLength(contentLen);
        resp->setBody(body);

        LOG_INFO << "Response packaged successfully";
    }
    catch (const std::exception& e)
    {
        LOG_ERROR << "Error in packageResp: " << e.what();

        resp->setStatusCode(http::HttpResponse::k500InternalServerError);
        resp->setStatusMessage("Internal Server Error");
        resp->setCloseConnection(true);
    }
}
