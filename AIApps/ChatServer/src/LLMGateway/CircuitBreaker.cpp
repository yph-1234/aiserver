#include "../../include/LLMGateway/CircuitBreaker.h"
#include <algorithm>
#include <iostream>

void CircuitBreaker::configure(int failureThreshold,
                               long long failureResetTimeoutMs,
                               long long recoveryTimeoutMs,
                               int halfOpenMaxCalls,
                               int successThreshold) {
    std::lock_guard<std::mutex> lock(mutex_);

    failureThreshold_ = std::max(1, failureThreshold);
    failureResetTimeoutMs_ = std::max(1LL, failureResetTimeoutMs);// long long 类型的 1
    recoveryTimeoutMs_ = std::max(0LL, recoveryTimeoutMs);// long long 类型的 0
    halfOpenMaxCalls_ = std::max(1, halfOpenMaxCalls);
    successThreshold_ = std::min(std::max(1, successThreshold), halfOpenMaxCalls_);

    state_ = CircuitState::CLOSED;//默认是关熔断
    consecutiveFailures_ = 0;
    openedTimeMs_ = 0;
    halfOpenCalls_ = 0;
    halfOpenSuccesses_ = 0;
    lastFailureTimeMs_ = 0;
    ++generation_;//代数，用来分辨是不是同一个周期的事件
}
//std::optional<T>：C++17 引入的模板，表示“可能有一个 T 值，也可能没有”。没有时是 std::nullopt。
std::optional<CircuitBreaker::Permit> CircuitBreaker::allowRequest() {
    std::lock_guard<std::mutex> lock(mutex_);

    if (state_ == CircuitState::CLOSED) {
        return generation_;
    }

    if (state_ == CircuitState::OPEN) {
        auto now = nowMs();
        //现在的时间-开熔断的时间如果大于熔断冷却时间就进入HALF_OPEN
        if (now - openedTimeMs_ >= recoveryTimeoutMs_) {
            state_ = CircuitState::HALF_OPEN;
            ++generation_;//代数加一
            halfOpenCalls_ = 0;
            halfOpenSuccesses_ = 0;
            std::cout << "[CircuitBreaker:" << backendId_
                      << "] OPEN -> HALF_OPEN" << std::endl;
        } else {
            return std::nullopt;
        }
    }

    if (state_ == CircuitState::HALF_OPEN) {
        //如果试探数大于等于最大试探数，返回空
        if (halfOpenCalls_ >= halfOpenMaxCalls_) {
            return std::nullopt;
        }
        ++halfOpenCalls_;
        return generation_;
    }

    return std::nullopt;
}

void CircuitBreaker::reportSuccess(Permit permit) {
    std::lock_guard<std::mutex> lock(mutex_);
    //避免不同周期的事件相互干扰
    if (permit != generation_) {
        return;
    }

    if (state_ == CircuitState::CLOSED) {
        // 成功不立即清零失败计数；只有失败窗口过期后才清零。
        // 这样可以避免 F,F,F,F,S,F 这类交替模式绕过熔断。
        auto now = nowMs();
        auto lastFailure = lastFailureTimeMs_;//上一次失败的时间
        //如果刚初始化（还未失败）或现在的时间-上次失败时间大于等于失败重置时间，就把连续失败数置0
        //而不是说有一次成功就把连续失败数置0
        if (lastFailure == 0 || now - lastFailure >= failureResetTimeoutMs_) {
            consecutiveFailures_ = 0;
        }
        return;
    }

    if (state_ == CircuitState::HALF_OPEN) {
        ++halfOpenSuccesses_;
        //只有半开状态连续成功次数大于等于恢复阈值且半开状态连续成功次数等于试探数，
        //即每次试探都成功才会关熔断
        if (halfOpenSuccesses_ >= successThreshold_ &&
            halfOpenSuccesses_ == halfOpenCalls_) {
            state_ = CircuitState::CLOSED;
            ++generation_;                 // 进入新纪元（下一轮新代次）
            consecutiveFailures_ = 0;      // 失败计数清零
            lastFailureTimeMs_ = 0;        // 失败时间戳清零
            openedTimeMs_ = 0;             // 冷却时间清零
            halfOpenCalls_ = 0;            // 试探请求数清零
            halfOpenSuccesses_ = 0;        // 成功次数清零
            std::cout << "[CircuitBreaker:" << backendId_
                      << "] HALF_OPEN -> CLOSED (recovered)" << std::endl;
        }
    }
}

void CircuitBreaker::reportFailure(Permit permit) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (permit != generation_) {
        return;
    }

    auto now = nowMs();
    //HALF_OPEN状态下只要失败一次就直接开熔断
    if (state_ == CircuitState::HALF_OPEN) {
        openedTimeMs_ = now;
        halfOpenCalls_ = 0;
        halfOpenSuccesses_ = 0;
        state_ = CircuitState::OPEN;
        ++generation_;
        std::cout << "[CircuitBreaker:" << backendId_
                  << "] HALF_OPEN probe failed -> OPEN" << std::endl;
        return;
    }

    if (state_ != CircuitState::CLOSED) {
        return;
    }
    //如果是close状态，到这里
    auto lastFailure = lastFailureTimeMs_;
    //如果不是第一次失败 且 现在的时间-上次失败时间大于等于失败重置时间，就把连续失败数置0
    if (lastFailure > 0 && now - lastFailure >= failureResetTimeoutMs_) {
        consecutiveFailures_ = 0;
    }

    lastFailureTimeMs_ = now;
    //否则连续失败数加一
    auto failures = ++consecutiveFailures_;
    //一旦连续失败数大于阈值就开熔断
    if (failures >= failureThreshold_) {
        openedTimeMs_ = now;
        halfOpenCalls_ = 0;
        halfOpenSuccesses_ = 0;
        state_ = CircuitState::OPEN;
        ++generation_;
        std::cout << "[CircuitBreaker:" << backendId_
                  << "] CLOSED -> OPEN (failures=" << failures
                  << ", threshold=" << failureThreshold_ << ")" << std::endl;
    }
}
/*
如果他本来就是halfopen那么只要失败一次就开熔断了，如果是以closed进来的，
那么要大于连续失败的次数才会设置为open，记录熔断开始时间，且在实际代码运行时，
还可能会出现连续失败，但是中间有少数成功，但是没有超过失败计数的重置间隔，
即中间会有reportSuccess，避免 F,F,F,F,S,F 这类交替模式绕过熔断对吧
*/
CircuitState CircuitBreaker::state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}
