#include "../../include/http/HttpResponse.h"
/*
HttpResponse 是服务器要发回给客户端的数据载体（容器）
*/
namespace
{

std::string makeChunkedFrame(const std::string& payload)
{
    char sizeLine[32];
    //这行代码把 payload.size() 转成 十六进制文本，写入 sizeLine，最多是sizeof sizeLine个字节
    snprintf(sizeLine, sizeof sizeLine, "%zx\r\n", payload.size());//%zx 16进制小写

    std::string frame(sizeLine);        //比如
    frame.append(payload);              //5\r\nhello\r\n
    frame.append("\r\n");
    return frame;
}

const char* lastChunk()
{
    return "0\r\n\r\n";
}

}


namespace http
{
//将 HttpResponse 对象按 HTTP 协议格式序列化为“状态行 + 响应头 + 空行 + 响应体”的字节流，
//并追加到输出缓冲区准备发送。服务器生成响应、准备发回客户端
void HttpResponse::appendToBuffer(muduo::net::Buffer* outputBuf) const
{
    // HttpResponse封装的信息格式化输出
    char buf[32]; 
    // 为什么不把状态信息放入格式化字符串中，因为状态信息有长有短，不方便定义一个固定大小的内存存储
    snprintf(buf, sizeof buf, "%s %d ", httpVersion_.c_str(), statusCode_);
    
    outputBuf->append(buf);
    outputBuf->append(statusMessage_);
    outputBuf->append("\r\n");

    if (closeConnection_) // 思考一下这些地方是不是可以直接移入近headers_中
    {
        outputBuf->append("Connection: close\r\n");
    }
    else
    {
        //snprintf(buf, sizeof buf, "Content-Length: %zd\r\n", body_.size());
        //outputBuf->append(buf);
        outputBuf->append("Connection: Keep-Alive\r\n");
    }

    for (const auto& header : headers_)
    { // 为什么这里不用格式化字符串？因为key和value的长度不定
        outputBuf->append(header.first);
        outputBuf->append(": "); 
        outputBuf->append(header.second);
        outputBuf->append("\r\n");
    }
    outputBuf->append("\r\n");
    
    outputBuf->append(body_);
}

void HttpResponse::setStatusLine(const std::string& version,
                                 HttpStatusCode statusCode,
                                 const std::string& statusMessage)
{
    httpVersion_ = version;
    statusCode_ = statusCode;
    statusMessage_ = statusMessage;
}

// 在 I/O 线程中发送 JSON 响应的便捷方法
// 构造 JSON 响应 + 序列化 + 发送 + 按需关闭”的便捷封装
void HttpResponse::sendJsonResponse(const muduo::net::TcpConnectionPtr& conn,
                                     const std::string& body,
                                     const std::string& version,
                                     bool close)
{
    HttpResponse resp(close);
    resp.setVersion(version);
    resp.setStatusCode(HttpResponse::k200Ok);
    resp.setStatusMessage("OK");
    resp.setContentType("application/json");//告诉客户端：body 是 JSON，请按 JSON 解析，不要当 HTML 或纯文本。
    resp.setContentLength(body.size());
    resp.setBody(body);//这里的body传的就是json格式的字符串

    muduo::net::Buffer buf;
    resp.appendToBuffer(&buf);//往buf里面追加数据
    conn->send(&buf);//发送数据
    if (close)
    {
        conn->shutdown();
    }
}
/*
SSE 是一种基于 HTTP 的轻量级推送技术。它的核心是单向通信：服务器建立连接后，
可以持续不断地向客户端发送文本数据，而客户端只需监听，不需要反复请求。
*/
void HttpResponse::sendSSEHeaders(const muduo::net::TcpConnectionPtr& conn) {
    if(!conn || !conn->connected()) return;

    HttpResponse resp(false);
    resp.setVersion("HTTP/1.1");
    resp.setStatusCode(HttpResponse::k200Ok);
    resp.setStatusMessage("OK");
    resp.setContentType("text/event-stream");
    resp.addHeader("Cache-Control", "no-cache");//禁止缓存。
    //一边生成一边发送，不需要知道长度
    resp.addHeader("Transfer-Encoding", "chunked");//chunk块一块一块的发送

    muduo::net::Buffer buf;
    resp.appendToBuffer(&buf);
    conn->send(&buf);
}

void HttpResponse::sendSSEChunk(const muduo::net::TcpConnectionPtr& conn, const std::string& data) {
    std::string payload = "data: " + data + "\n\n";
    conn->send(makeChunkedFrame(payload));
}

void HttpResponse::sendSSEError(const muduo::net::TcpConnectionPtr& conn, const std::string& errorJson) {
    std::string payload = "data: " + errorJson + "\n\n";
    conn->send(makeChunkedFrame(payload));
    conn->send(lastChunk());//发 chunked 结束块
}
//[DONE] 不是 SSE 规范里的特殊标记，而是应用层约定。OpenAI 的流式 API 就用这个：
//客户端看到 data: [DONE] 就知道“模型输出完了”，可以关闭 UI 的“正在生成”状态。
void HttpResponse::sendSSEEnd(const muduo::net::TcpConnectionPtr& conn) {
    std::string payload = "data: [DONE]\n\n";
    conn->send(makeChunkedFrame(payload));
    conn->send(lastChunk());
}
}
// namespace http
