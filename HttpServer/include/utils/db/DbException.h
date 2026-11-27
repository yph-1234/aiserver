#pragma once
#include <stdexcept>
#include <string>
//自定义异常类，继承标准库的 std::runtime_error
namespace http {
    namespace db {

        class DbException : public std::runtime_error
        {
        public:
            explicit DbException(const std::string& message)
                : std::runtime_error(message) {}

            explicit DbException(const char* message)
                : std::runtime_error(message) {}
        };

    } // namespace db
} // namespace http
