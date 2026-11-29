#include"../include/AIUtil/AIFactory.h"


StrategyFactory& StrategyFactory::instance() {
    static StrategyFactory factory;
    return factory;
}
//绑定id和创建器
void StrategyFactory::registerStrategy(const std::string& name, Creator creator) {
    creators[name] = std::move(creator);
}
//先根据旧id找新id，根据id找创建器
std::shared_ptr<AIStrategy> StrategyFactory::create(const std::string& name) {
    std::string resolved = resolveAlias(name);
    auto it = creators.find(resolved);
    if (it == creators.end()) {
        throw std::runtime_error("Unknown strategy: " + name);
    }
    return it->second();
}
//在旧id里面找，找到了就返回新id，没找到就返回旧id
std::string StrategyFactory::resolveAlias(const std::string& name) const {
    auto it = aliases_.find(name);
    return (it != aliases_.end()) ? it->second : name;
}
//
void StrategyFactory::loadFromConfig(const std::string& configPath) {
    std::ifstream f(configPath);
    if (!f.is_open()) {
        std::cerr << "[Warning] Cannot open model config: " << configPath
                  << ", using built-in defaults" << std::endl;
        return;
    }

    json config = json::parse(f);//把文件内容解析为json格式

    // 加载默认模型
    if (config.contains("default_model")) {
        defaultModel_ = config["default_model"].get<std::string>();
    }

    // 加载别名映射（兼容旧版数字 ID）
    // 把新旧id存入map
    if (config.contains("aliases")) {
        for (auto& [alias, target] : config["aliases"].items()) {
            aliases_[alias] = target.get<std::string>();
        }
    }

    // 加载模型定义并注册
    for (const auto& model : config["models"]) {
        std::string id   = model["id"];
        std::string name = model["name"];
        std::string url  = model["api_url"];
        std::string key  = model.value("api_key", "");
        std::string type = model.value("type", "mcp");
        int maxContext = model.value("max_context", 0);
        // 根据不同的类型，注册不同的创建器
        if (type == "rag") {
            registerStrategy(id, [=] {//[=]（按值捕获）
                return std::make_shared<AliyunRAGStrategy>(name, url, key, maxContext);
            });
        } else {
            registerStrategy(id, [=] {
                return std::make_shared<GenericAIStrategy>(name, url, key, maxContext);
            });
        }

    }

    std::cout << "[Model] Default model: " << defaultModel_ << std::endl;
}
