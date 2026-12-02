#include"../include/AIUtil/AIHelper.h"
#include"../include/AIUtil/MQManager.h"
#include"../include/LLMGateway/LLMGateway.h"
#include <stdexcept>
#include<chrono>

// 构造函数
AIHelper::AIHelper() {
    // 使用配置文件中的默认模型
    auto& factory = StrategyFactory::instance();
    strategy = factory.create(factory.getDefaultModel());
}

void AIHelper::setStrategy(std::shared_ptr<AIStrategy> strat) {
    strategy = strat;
}


// 设置默认模型
//void AIHelper::setModel(const std::string& modelName) {
  //  model_ = modelName;
//}

// 添加一条用户消息
void AIHelper::addMessage(int userId,const std::string& userName, bool is_user,const std::string& userInput, std::string sessionId) {
    auto now = std::chrono::system_clock::now();//当前时间
    auto duration = now.time_since_epoch();//纪元到现在的时长----一个非常大的数
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();// 转成整数
    // mutex_ 由调用方（chat）持有，此处不再重复加锁
    messages.push_back({ userInput,ms });
    //消息队列异步入库
    pushMessageToMysql(userId, userName, is_user, userInput, ms, sessionId);
}
// 恢复消息
void AIHelper::restoreMessage(const std::string& userInput,long long ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    messages.push_back({ userInput,ms });
}

// 统一设置模型策略并打印日志
void AIHelper::prepareStrategy(const std::string& modelType) {
    setStrategy(StrategyFactory::instance().create(modelType));
    std::cout << "[AIHelper] modelType=" << modelType
              << " -> strategy: model=" << strategy->getModel()
              << " url=" << strategy->getApiUrl() << std::endl;
}

// 执行一次非流式工具路由请求；临时 prompt 不会进入持久化会话。
ToolCallParseResult AIHelper::executeToolRoutePrompt(int userId,
                                                      const std::string& prompt,
                                                      const std::string& modelType,
                                                      AIConfig& config) {
    std::cout << "[AIHelper::routeToolCall] routePrompt preview="
              << prompt.substr(0, 120) << std::endl;//调试输出，打印 prompt 前 120 字符
    messages.push_back({prompt, 0});//时间戳为0，因为不入库保存

    try {
        json request = buildRequestWithContext();//拿到所有的上下文
        json response = executeCurl(request, userId, modelType);//阻塞等拿到完整响应
        std::string rawResult = strategy->parseResponse(response);//根据策略拿到实际的文本响应
        messages.pop_back();//这次调用加的 prompt 不进数据库，用完就撤。

        std::cout << "[AIHelper::routeToolCall] routeResult=" << rawResult << std::endl;
        return config.parseAndValidateToolCall(rawResult);
    } catch (...) {
        messages.pop_back();
        throw;
    }
}

// 工具路由：首次解析无效时，只进行一次格式纠正请求。
ToolCallParseResult AIHelper::routeToolCall(int userId,
                                             const std::string& userQuestion,
                                             const std::string& modelType,
                                             AIConfig& config) {
    ToolCallParseResult first = executeToolRoutePrompt(
        userId, config.buildPrompt(userQuestion), modelType, config);
    if (first.status != ToolCallParseStatus::kInvalid) {
        return first;
    }

    std::cerr << "[AIHelper::routeToolCall] invalid tool JSON, retrying repair: "
              << first.error << std::endl;
    ToolCallParseResult repaired = executeToolRoutePrompt(
        userId, config.buildToolCallRepairPrompt(first.call.rawResponse), modelType, config);
    if (repaired.status == ToolCallParseStatus::kInvalid) {
        repaired.error = "首次解析失败: " + first.error + "; 格式纠正失败: " + repaired.error;
    }
    return repaired;
}

// 流式最终回答：基于当前 messages 构造请求，调用网关流式接口
void AIHelper::completeStreaming(int userId,
                                 const std::string& modelType,
                                 ChunkCallback onChunk,
                                 std::string& fullResult) {
    json payload = buildRequestWithContext();
    strategy->enableStreaming(payload);//根据策略来分配对应的流式设置

    std::cout << "[AIHelper::completeStreaming] url=" << strategy->getApiUrl() << std::endl;

    auto extraHeaders = strategy->getExtraHeaders();//根据策略来添加额外的头
    LLMGateway::instance().callStreaming(
        modelType, payload,
        strategy->getApiUrl(), strategy->getApiKey(),
        userId,
        [&](const std::string& chunk) {
            std::string parsedChunk = strategy->parseStreamChunk(chunk);//根据策略拿到实际文本
            if (!parsedChunk.empty()) {//非空则拼接完整回答
                fullResult += parsedChunk;
                onChunk(parsedChunk);//逐个token发送
            }
        },
        extraHeaders
    );
}

// 统一聊天入口：所有响应均通过 SSE 流式返回
void AIHelper::chat(int userId,
                    std::string userName,
                    std::string sessionId,
                    std::string userQuestion,
                    std::string modelType,
                    bool enableTools,
                    ChunkCallback onChunk) {
    std::lock_guard<std::mutex> lock(mutex_);
    prepareStrategy(modelType);

    // ── 分支 1：不需要工具 → 直接流式回答 ──
    //不需要工具或者不支持工具，直接把用户问题入库，拿到流式回答然后入库
    if (!enableTools || !strategy->supportTools()) {
        addMessage(userId, userName, true, userQuestion, sessionId);
        std::string fullResult;
        completeStreaming(userId, modelType, onChunk, fullResult);
        addMessage(userId, userName, false, fullResult, sessionId);
        return;
    }

    // ── 分支 2：需要工具 → 路由 → 工具执行 → 流式最终回答 ──
    AIConfig config;
    // 根据路径加载配置，如果失败就降级为不用工具直接流式回答
    if (!config.loadFromFile("../AIApps/ChatServer/resource/config.json")) {
        std::cerr << "[AIHelper] Config load failed, falling back to direct streaming" << std::endl;
        addMessage(userId, userName, true, userQuestion, sessionId);
        std::string fullResult;
        completeStreaming(userId, modelType, onChunk, fullResult);
        addMessage(userId, userName, false, fullResult, sessionId);
        return;
    }

    // 第一次调用：工具路由（非流式）
    ToolCallParseResult routeResult;
    try {
        //配置加载成功，调用工具路由
        /*
        第一次路由响应格式无效	返回 kInvalid，`routeToolCall()` 再发一次格式纠正请求
        第二次响应格式仍无效	返回 kInvalid，不抛异常，因此不进入 catch
        第一次或第二次请求遇到网络、超时、限流、熔断等异常	异常从 routeToolCall() 传出来，进入 catch
        */
        routeResult = routeToolCall(userId, userQuestion, modelType, config);
    } catch (const std::exception& e) {
        std::string err = "[路由调用失败] " + std::string(e.what());
        std::cerr << "[AIHelper] " << err << std::endl;
        addMessage(userId, userName, true, userQuestion, sessionId);
        addMessage(userId, userName, false, err, sessionId);
        onChunk(err);
        return;
    }

    AIToolCall call;
    //如果第一次路由失败且修复也失败
    if (routeResult.status == ToolCallParseStatus::kInvalid) {
        // 格式纠正仍失败时，不执行工具，按普通对话路径继续。
        std::cerr << "[AIHelper] Tool route rejected; falling back without tool: "
                  << routeResult.error << std::endl;
        call.rawResponse = routeResult.call.rawResponse;
    } else {
        call = std::move(routeResult.call);
    }

    // 执行工具调用（如果需要）
    json toolResult;
    if (call.isToolCall) {
        AIToolRegistry registry;
        if (!registry.hasTool(call.toolName)) {
            // 配置与注册表不一致时，拒绝执行并降级为普通回答。
            std::cerr << "[AIHelper] Tool is not registered: " << call.toolName << std::endl;
            call.isToolCall = false;
        }
        try {
            if (call.isToolCall) { 
                //invoke 是“按工具名找到对应工具的实现，用给定参数执行它，返回结果”
                toolResult = registry.invoke(call.toolName, call.args);//真正执行工具，比如调天气 API、查数据库、算数学。
                std::cout << "[AIHelper] Tool call success: " << call.toolName << std::endl;
            }
        } catch (const std::exception& e) {
            std::string err = "[工具调用失败] " + std::string(e.what());
            std::cerr << "[AIHelper] " << err << std::endl;
            addMessage(userId, userName, true, userQuestion, sessionId);
            addMessage(userId, userName, false, err, sessionId);
            onChunk(err);
            return;
        }
    }

    // 构造最终给模型的输入
    std::string finalPrompt = call.isToolCall
        ? config.buildToolResultPrompt(userQuestion, call.toolName, call.args, toolResult)
        : userQuestion;

    std::cout << "[AIHelper] finalPrompt preview="
              << finalPrompt.substr(0, 120) << std::endl;

    // 临时压入 messages 用于 LLM 上下文；回答落库前弹出
    messages.push_back({finalPrompt, 0});

    // 第二次调用：流式最终回答
    std::string fullResult;
    try {
        completeStreaming(userId, modelType, onChunk, fullResult);
    } catch (...) {
        messages.pop_back();
        throw;
    }
    messages.pop_back();

    // 落库：只保存原始用户问题和最终 AI 答案
    addMessage(userId, userName, true, userQuestion, sessionId);
    addMessage(userId, userName, false, fullResult, sessionId);
}
// 发送自定义请求体
json AIHelper::request(const json& payload) {
    return executeCurl(payload, 0, strategy->getModel());
}

std::vector<std::pair<std::string, long long>> AIHelper::GetMessages() {
    std::lock_guard<std::mutex> lock(mutex_);
    return this->messages;
}


// 内部方法：通过网关执行 HTTP 请求，返回原始 JSON
// executeCurl 是 AIHelper 和 LLMGateway 之间的桥：把 strategy 准备好的 payload（完整请求体）、
// API 地址、key、用户 ID、模型类型交给网关
json AIHelper::executeCurl(const json& payload, int userId, const std::string& modelType) {
    std::cout << "[AIHelper] request via gateway, model=" << modelType
              << " url=" << strategy->getApiUrl() << std::endl;

    return LLMGateway::instance().call(
        modelType,
        payload,//json请求体
        strategy->getApiUrl(),//api地址
        strategy->getApiKey(),//api key
        userId);
}

// curl 回调函数，把返回的数据写到 string buffer
size_t AIHelper::WriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t totalSize = size * nmemb;
    std::string* buffer = static_cast<std::string*>(userp);//强转为string* 
    buffer->append(static_cast<char*>(contents), totalSize);//强转为char*
    return totalSize;
}
//把字符串里的特殊字符转成“带反斜杠的转义序列”
std::string AIHelper::escapeString(const std::string& input) {
    std::string output;
    output.reserve(input.size() * 2);//最坏的情况是每一个字符都要转义，扩容为原来的两倍
    for (char c : input) {
        switch (c) {
            case '\\': output += "\\\\"; break;
            case '\'': output += "\\\'"; break;
            case '\"': output += "\\\""; break;
            case '\n': output += "\\n"; break;
            case '\r': output += "\\r"; break;
            case '\t': output += "\\t"; break;
            default:   output += c; break;
        }
    }
    return output;
}

// 辅助方法：上下文窗口裁剪
json AIHelper::buildRequestWithContext() {
    int maxContext = strategy->getMaxContext();
    int total = static_cast<int>(messages.size()); // 总消息数量

    // 不需要裁剪上下文
    if(maxContext <= 0 || total <= maxContext * 2 + 2){//最开始的两条消息+最大对话轮数*2
        return strategy->buildRequest(messages);
    }

    // 裁剪上下文：保留最新maxContext轮对话
    int recent = maxContext * 2; // 每轮对话包含用户和AI两条消息
    int omitted = (total - recent - 2) / 2; // 被裁剪掉的轮数（总消息数-最大保存的消息数量）/2就是被裁剪的轮数

    // 构建送入模型的上下文窗口
    std::vector<std::pair<std::string, long long>> context;
    //把最原始的两条对话和最新的recent条对话保存在context中，奇数为ai回答，偶数为用户提问
    context.push_back(messages[0]); // 用户最早的提问
    context.push_back(messages[1]); // ai最早的回答
    for(int i = total - recent; i < total; ++i){//
        context.push_back(messages[i]);
    }

    json payload = strategy->buildRequest(context);
    // 告知模型有消息被裁剪
    json sysMsg;                                                                                                    //{
    sysMsg["role"] = "system";                                                                                     //"model": "gpt-4",
    sysMsg["content"] = "注意：由于上下文长度限制，中间有" + std::to_string(omitted)                                 // "messages": [
                        + "轮对话被裁剪，请根据当前剩余窗口内容回答用户的问题。";                                      //     { "role": "user", "content": "你好" },
    auto& msgArray = payload["messages"];//拿到 payload 里 "messages" 字段的引用，后续修改直接作用在 payload 上      //     { "role": "assistant", "content": "你好呀" }                                                                                                  //     {
    msgArray.insert(msgArray.begin() + 2, sysMsg); // 插入到第一轮对话之后                                            // ]                                                             // "model": "gpt-4",
    return payload;                                                                                                // }        
}

void AIHelper::pushMessageToMysql(int userId, const std::string& userName, bool is_user, const std::string& userInput,long long ms, std::string sessionId) {
    std::string safeUserName = escapeString(userName);
    std::string safeUserInput = escapeString(userInput);

    std::string sql = "INSERT INTO chat_message (id, username, session_id, is_user, content, ts) VALUES ("
        + std::to_string(userId) + ", "
        + "'" + safeUserName + "', "
        + sessionId + ", "
        + std::to_string(is_user ? 1 : 0) + ", "
        + "'" + safeUserInput + "', "
        + std::to_string(ms) + ")";

    //改成消息队列异步执行mysql操作，用于流量削峰与解耦逻辑
    MQManager::instance().publish("sql_queue", sql);//往名为 sql_queue 的队列投递一条消息，消息内容是 sql（一条待执行的 SQL 语句
}
