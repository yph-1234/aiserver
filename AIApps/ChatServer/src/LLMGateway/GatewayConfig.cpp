#include "../../include/LLMGateway/GatewayConfig.h"
#include <fstream>
#include <iostream>

bool GatewayConfig::loadFromFile(const std::string& path) {
    std::ifstream f(path);   // 打开配置文件
    if (!f.is_open()) {      // 打开失败（文件不存在/无权限）
        std::cerr << "[GatewayConfig] Cannot open config file: " << path
                << ", gateway disabled" << std::endl;
        enabled = false;     // 打不开配置文件 -> 关闭网关，走直通模式
        return false;        // 返回加载失败
    }

    try {
        // 将整个 JSON 文件流解析为 JSON 对象
        json cfg = json::parse(f);

        // ---- enabled ----
        // 读取网关总开关，缺省为 true（如果没写这个字段，默认开启）
        enabled = cfg.value("enabled", true);
        if (!enabled) {
            // 如果配置为关闭，打印日志并直接返回 true（表示配置加载成功，只是网关不启用）
            std::cout << "[GatewayConfig] Gateway is disabled" << std::endl;
            return true; 
        }

        // ---- backends ----
        // 检查配置里是否有 "backends" 节点
        if (cfg.contains("backends")) {
            // 遍历 backends 对象里的每一个键值对，id 是后端标识，be 是对应的配置
            for (auto& [id, be] : cfg["backends"].items()) {
                BackendConfig bc;
                // 读取后端 ID
                bc.id        = id;
                // 读取 API 地址，缺省为空串
                bc.apiUrl    = be.value("api_url", "");
                // 读取 API 密钥，缺省为空串
                bc.apiKey    = be.value("api_key", "");
                // 读取该后端对应的模型名，缺省为空串（如果为空，tryBackend 里就不会替换请求里的 model 字段）
                bc.modelName = be.value("model_name", "");
                
                // 将解析好的后端配置存入内存中的 backends 映射表
                backends[id] = bc;
                
                // 打印加载日志，方便排查
                std::cout << "[GatewayConfig] Backend: " << id
                        << " -> " << bc.modelName << std::endl;
            }
        }

        // ---- rate_limit ----
        // 检查配置里是否有 "rate_limit" 节点
        if (cfg.contains("rate_limit")) {
            auto& rl = cfg["rate_limit"];   // 取限流配置的引用，避免拷贝

            // ----- 后端级限流（针对每个模型厂商 API） -----
            if (rl.contains("per_backend")) {
                // 遍历每个后端的限流配置，id 是后端标识（如 "openai-gpt4"）
                for (auto& [id, entry] : rl["per_backend"].items()) {
                    RateLimitEntry e;
                    // 每秒补充的令牌数（稳态速率），缺省 10.0
                    e.requestsPerSecond = entry.value("requests_per_second", 10.0);
                    // 令牌桶最大容量（允许的突发并发），缺省 5.0
                    e.burstSize         = entry.value("burst_size", 5.0);
                    // 存入后端限流表，key 为后端 ID
                    backendRateLimits[id] = e;
                }
            }

            // ----- 用户级限流（针对所有终端用户，每人独立桶） -----
            if (rl.contains("per_user")) {
                auto& pu = rl["per_user"];
                // 每个用户每秒补充的令牌数，缺省 3.0
                userRps   = pu.value("requests_per_second", 3.0);
                // 每个用户令牌桶的最大容量（允许的突发并发），缺省 2.0
                userBurst = pu.value("burst_size", 2.0);
            }
        }

        // ---- circuit_breaker ----
        if (cfg.contains("circuit_breaker")) {
            auto& cb = cfg["circuit_breaker"];
            // 新字段：连续失败次数 + 时间衰减窗口。
            // 兼容旧字段：min_requests -> failure_threshold，window_ms -> failure_reset_timeout_ms，
            // half_open_max_in_flight -> half_open_max_calls，half_open_max_requests -> success_threshold。
            cbFailureThreshold      = cb.value("failure_threshold", cb.value("min_requests", 5));
            cbFailureResetTimeoutMs = cb.value("failure_reset_timeout_ms", cb.value("window_ms", 10000LL));
            cbRecoveryTimeoutMs     = cb.value("recovery_timeout_ms", 30000LL);
            cbHalfOpenMaxCalls      = cb.value("half_open_max_calls", cb.value("half_open_max_in_flight", 2));
            cbSuccessThreshold      = cb.value("success_threshold", cb.value("half_open_max_requests", 2));
        }

        // ---- timeout ----
        if (cfg.contains("timeout")) {
            auto& to = cfg["timeout"];
            connectTimeoutMs = to.value("connect_timeout_ms", 5000LL);
            requestTimeoutMs = to.value("request_timeout_ms", 60000LL);
        }

        // ---- routing ----
        //它从 JSON 配置文件里，读取出每个路由 ID 对应的“备用/降级节点链”（Fallback Chain），存到内存字典里，并打印出来
        if (cfg.contains("routing")) {
            for (auto& [id, entry] : cfg["routing"].items()) {
                std::vector<std::string> chain;
                if (entry.contains("fallback")) {
                    for (auto& fb : entry["fallback"]) {
                        chain.push_back(fb.get<std::string>());
                    }
                }
                routing[id] = chain;
                std::cout << "[GatewayConfig] Route: " << id;
                for (auto& fb : chain) std::cout << " -> " << fb;
                std::cout << std::endl;
            }
        }

        validate();
        std::cout << "[GatewayConfig] Loaded successfully" << std::endl;
        return true;

    } catch (const std::exception& e) {
        std::cerr << "[GatewayConfig] Parse error: " << e.what()
                  << ", gateway disabled" << std::endl;
        enabled = false;
        return false;
    }
}

void GatewayConfig::validate() const {
    for (auto& [id, chain] : routing) {
        for (auto& fb : chain) {
            if (backends.find(fb) == backends.end()) {
                std::cerr << "[GatewayConfig] WARNING: fallback '" << fb
                          << "' referenced in routing for '" << id
                          << "' but not defined in backends" << std::endl;
            }
        }
    }
}
