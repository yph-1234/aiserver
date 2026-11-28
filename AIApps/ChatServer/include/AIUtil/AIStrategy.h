#pragma once
#include <string>
#include <vector>
#include <utility>
#include <iostream>
#include <sstream>
#include <memory>

#include "../../../../HttpServer/include/utils/JsonUtil.h"

// 抽象基类：定义 AI 策略的接口
class AIStrategy {
public:
    virtual ~AIStrategy() = default;

    virtual std::string getApiUrl() const = 0;
    virtual std::string getApiKey() const = 0;
    virtual std::string getModel() const = 0;

    virtual json buildRequest(const std::vector<std::pair<std::string, long long>>& messages) const = 0;
    virtual std::string parseResponse(const json& response) const = 0;
    virtual std::string parseStreamChunk(const std::string& jsonStr) const = 0;
    virtual bool supportTools() const {return false;}
    virtual int getMaxContext() const { return 0; }

    // 在 payload 中设置流式参数。默认按 OpenAI 兼容接口设置 stream=true。
    // 子类（如 AliyunRAGStrategy）可按自身接口格式重写。
    virtual void enableStreaming(json& payload) const {
        payload["stream"] = true;
    }
    // 属于RAG模型的专属增加Header的虚函数
    virtual std::vector<std::pair<std::string, std::string>> getExtraHeaders(){return {};}
};

// 通用策略类：支持所有 OpenAI 兼容 API（DeepSeek、OpenAI、Ollama、vLLM 等）
// 所有参数从构造函数传入，不再硬编码
class GenericAIStrategy : public AIStrategy {
public:
    GenericAIStrategy(const std::string& modelName,
                      const std::string& apiUrl,
                      const std::string& apiKey,
                      int maxContext)
        : modelName_(modelName), apiUrl_(apiUrl), apiKey_(apiKey), maxContext_(maxContext)
    {
        
    }

    std::string getApiUrl() const override { return apiUrl_; }
    std::string getApiKey() const override { return apiKey_; }
    std::string getModel() const override { return modelName_; }
                                                    //消息内容   时间戳
    json buildRequest(const std::vector<std::pair<std::string, long long>>& messages) const override {
        json payload;
        payload["model"] = modelName_;                          //{
        json msgArray = json::array();                          //    "model": "qwen-max",
        for (size_t i = 0; i < messages.size(); ++i) {          //    "messages": [
            json msg;                                           //    { "role": "user",      "content": "你好" },
            //偶数为user，奇数assistant，轮流来                         { "role": "assistant", "content": "你好呀" }
            msg["role"] = (i % 2 == 0) ? "user" : "assistant";  //   ]
            msg["content"] = messages[i].first;                 //}
            msgArray.push_back(msg);
        }
        payload["messages"] = msgArray;
        return payload;
    }
    //解析响应                                                              //{
    std::string parseResponse(const json& response) const override {        //  "choices": [                ← 候选数组
        if (response.contains("choices") && !response["choices"].empty()) { //       {
            return response["choices"][0]["message"]["content"];            //          "message": {        ← 第 0 个候选的消息
        }                                                                   //               "role": "assistant","content": "北京今天晴，25 度。"  ← 要取的内容
        return {};                                                          // }
    }                                                                       // }]}
    //解析流式chunk
    std::string parseStreamChunk(const std::string& jsonStr) const override {
        try{
            auto j = json::parse(jsonStr);//把一个 chunk 的原始字符串，比如 {"choices":[{"delta":{"content":"你"}}]}解析成json对象
            if(j.contains("choices") && !j["choices"].empty()) {
                auto choice = j["choices"][0];
                if (choice.contains("delta") && choice["delta"].contains("content")) {
                    return choice["delta"]["content"];//拿到的就是文本“你”
                }
            }
            return {};
        }catch(...){
            return {};
        }
    }
    
    bool supportTools() const override {
        return true;
    }

    int getMaxContext() const override {
        return maxContext_; // 默认上下文长度限制，实际值可从配置文件读取
    }

private:
    std::string modelName_;
    std::string apiUrl_;
    std::string apiKey_;
    int maxContext_;
};

// RAG 策略类：阿里云 DashScope RAG 专用格式
// 请求格式为 input.prompt，响应解析路径为 output.text
class AliyunRAGStrategy : public AIStrategy {
public:
    AliyunRAGStrategy(const std::string& modelName,
                      const std::string& apiUrl,
                      const std::string& apiKey,
                      int maxContext)
        : modelName_(modelName), apiUrl_(apiUrl), apiKey_(apiKey), maxContext_(maxContext)
    {}

    std::string getApiUrl() const override { return apiUrl_; }
    std::string getApiKey() const override { return apiKey_; }
    std::string getModel() const override { return modelName_; }

    json buildRequest(const std::vector<std::pair<std::string, long long>>& messages) const override {
        std::ostringstream prompt;
        for (size_t i = 0; i < messages.size(); ++i) {
            prompt << ((i % 2 == 0) ? "用户: " : "助手: ") << messages[i].first << "\n";
        }
        json payload;
        payload["input"]["prompt"] = prompt.str();//"input": {"prompt": "用户: 你好\n助手: 你好呀\n用户: 今天天气如何\n"}
        payload["parameters"] = json::object();//创建一个空json对象 {} 作为 parameters
        return payload;
    }

    std::string parseResponse(const json& response) const override {
        if (response.contains("output") && response["output"].contains("text")) {
            return response["output"]["text"];
        }
        if (response.contains("message")) {
            return "[RAG Error] " + response["message"].get<std::string>();
        }
        return "[RAG Error] Unexpected response: " + response.dump();
    }
    //通义千问/RAG 风格的非流式响应里取 output.text
    std::string parseStreamChunk(const std::string& jsonStr) const override {
        try{
            auto j = json::parse(jsonStr);
            if(j.contains("output") && j["output"].contains("text")) {
                return j["output"]["text"];
            }
            return {};
        }catch(...){
            return {};
        }
    }
    
    int getMaxContext() const override {
        return maxContext_; // 默认上下文长度限制，实际值可从配置文件读取
    }
    //通义千问这个具体 strategy 的实现
    std::vector<std::pair<std::string, std::string>> getExtraHeaders() override{
        return{{"X-DashScope-SSE", "enable"}};
    }
    void enableStreaming(json& payload) const override {
        payload["parameters"]["incremental_output"] = true;
    }

private:
    std::string modelName_;
    std::string apiUrl_;
    std::string apiKey_;
    int maxContext_;
};
