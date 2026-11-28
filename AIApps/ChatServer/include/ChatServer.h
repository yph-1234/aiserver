#pragma once

#include <atomic>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <mutex>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <string>
#include <vector>


#include "../../../HttpServer/include/http/HttpServer.h"
#include "../../../HttpServer/include/utils/MysqlUtil.h"
#include "../../../HttpServer/include/utils/FileUtil.h"
#include "../../../HttpServer/include/utils/JsonUtil.h"
#include "../../../HttpServer/include/utils/ThreadPool.h"
#include"AIUtil/AISpeechProcessor.h"
#include"AIUtil/AIHelper.h"
#include"AIUtil/ImageRecognizer.h"
#include"AIUtil/base64.h"
#include"AIUtil/MQManager.h"


class ChatLoginHandler;
class ChatRegisterHandler;
class ChatLogoutHandler;
class ChatHandler;
class ChatEntryHandler;
class ChatSendHandler;
class ChatHistoryHandler;

class AIMenuHandler;
class AIUploadHandler;
class AIUploadSendHandler;

//
class ChatCreateAndSendHandler;
class ChatSessionsHandler;
class ChatSpeechHandler;

class ChatServer {
public:
	ChatServer(int port,
		const std::string& name,
		muduo::net::TcpServer::Option option = muduo::net::TcpServer::kNoReusePort);

	void setThreadNum(int numThreads);
	void start();
	void initChatMessage();
private:
	friend class ChatLoginHandler;
	friend class ChatRegisterHandler;
	friend class ChatLogoutHandler;
	friend class ChatHandler;
	friend class ChatEntryHandler;
	friend class ChatSendHandler;
	friend class AIMenuHandler;
	friend class AIUploadHandler;
	friend class AIUploadSendHandler;
	friend class ChatHistoryHandler;
	friend class ChatDeleteSessionHandler;

	friend class ChatCreateAndSendHandler;
	friend class ChatSessionsHandler;
	friend class ChatSpeechHandler;

private:
	void initialize();
	void initializeSession();
	void initializeRouter();
	void initializeMiddleware();
	

	void readDataFromMySQL();

	void packageResp(const std::string& version, http::HttpResponse::HttpStatusCode statusCode,
		const std::string& statusMsg, bool close, const std::string& contentType,
		int contentLen, const std::string& body, http::HttpResponse* resp);

	void setSessionManager(std::unique_ptr<http::session::SessionManager> manager)
	{
		httpServer_.setSessionManager(std::move(manager));
	}
	http::session::SessionManager* getSessionManager() const
	{
		return httpServer_.getSessionManager();
	}

	http::HttpServer	httpServer_;

	http::MysqlUtil		mysqlUtil_;

	std::unique_ptr<http::utils::ThreadPool> businessPool_;


	

	// std::unordered_map<int, std::shared_ptr<AIHelper>> chatInformation;
	// 哈希表：一个用户对应多个会话，每个会话对应一个 AIHelper 实例
	/*
	用户会话上下文仓库：unordered_map<userId, unordered_map<sessionId, AIHelper>>，保存每个用户的每个会话对应的 
	AIHelper（内含对话历史 messages 和策略），用于 AI 聊天时按 userId + sessionId 找回对话上下文。
	*/                 //用户id                     //会话id             //会话实例
	std::unordered_map<int, std::unordered_map<std::string,std::shared_ptr<AIHelper> > > chatInformation;
	std::mutex	mutexForChatInformation;
	/*
	用户图像识别器仓库：unordered_map<userId, shared_ptr<ImageRecognizer>>，保存每个用户对应的图像识别器实例，
	用于处理该用户上传图片的识别请求。
	*/
	std::unordered_map<int, std::shared_ptr<ImageRecognizer> > ImageRecognizerMap;
	std::mutex	mutexForImageRecognizerMap;
	/*
	用户会话 ID 列表：unordered_map<userId, vector<sessionId>>，保存每个用户拥有的所有会话 ID，
	通常用于列出该用户的会话列表、或恢复历史时记录哪些会话属于哪个用户。
	*/
	std::unordered_map<int,std::vector<std::string> > sessionsIdsMap;
	std::mutex mutexForSessionsId;

public:
	// 业务池接口
	http::utils::ThreadPool* getBusinessPool() const { return businessPool_.get(); }

};