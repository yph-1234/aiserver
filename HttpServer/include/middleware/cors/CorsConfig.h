#pragma once

#include <string>
#include <vector>

namespace http 
{
namespace middleware 
{

struct CorsConfig 
{
    std::vector<std::string> allowedOrigins;   // 允许哪些源访问
    std::vector<std::string> allowedMethods;   // 允许哪些 HTTP 方法
    std::vector<std::string> allowedHeaders;   // 允许客户端带哪些请求头
    bool allowCredentials = false;             // 是否允许携带 Cookie / 凭证
    int maxAge = 3600;                         // 预检结果缓存多少秒
    
    static CorsConfig defaultConfig() 
    {
        CorsConfig config;
        config.allowedOrigins = {"*"};//{"*"} 表示任意源
        config.allowedMethods = {"GET", "POST", "PUT", "DELETE", "OPTIONS"};//允许的方法
        config.allowedHeaders = {"Content-Type", "Authorization"}; // 允许客户端在请求里带的头
        return config;
    }
};

} // namespace middleware
} // namespace http
