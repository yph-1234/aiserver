#include "../../../include/utils/db/DbConnection.h"
#include "../../../include/utils/db/DbException.h"
#include <muduo/base/Logging.h>

namespace http
{
    namespace db
    {

        DbConnection::DbConnection(const std::string& host,
            const std::string& user,
            const std::string& password,
            const std::string& database)
            : host_(host)
            , user_(user)
            , password_(password)
            , database_(database)
        {
            try
            {
                sql::mysql::MySQL_Driver* driver = sql::mysql::get_mysql_driver_instance();//拿到一个单例的MySQL驱动指针
                //driver->connect(host, user, password)：返回 sql::Connection*（裸指针）
                conn_.reset(driver->connect(host_, user_, password_));//conn_.reset(...)：把裸指针交给 conn_ 管理。
                if (conn_)//连接成功
                {
                    conn_->setSchema(database_);//设置数据库

                    // 设置连接属性
                    conn_->setClientOption("OPT_RECONNECT", "true");//自动重连
                    conn_->setClientOption("OPT_CONNECT_TIMEOUT", "10");//连接超时
                    conn_->setClientOption("multi_statements", "false");//禁用多语句执行

                    // 设置字符集
                    std::unique_ptr<sql::Statement> stmt(conn_->createStatement());//创建一个sql语句对象
                    stmt->execute("SET NAMES utf8mb4");//执行对应的sql语句

                    LOG_INFO << "Database connection established";
                }
            }
            catch (const sql::SQLException& e)
            {
                LOG_ERROR << "Failed to create database connection: " << e.what();
                throw DbException(e.what());
            }
        }

        DbConnection::~DbConnection()
        {
            try
            {
                cleanup();
            }
            catch (...)
            {
                // 析构函数中不抛出异常
            }
            LOG_INFO << "Database connection closed";
        }
        //用 SELECT 1 做连接探活
        bool DbConnection::ping()
        {
            std::lock_guard<std::mutex> lock(mutex_);
            try
            {
                std::unique_ptr<sql::Statement> stmt(conn_->createStatement());
                //executeQuery()：直接返回结果集 只能 SELECT
                std::unique_ptr<sql::ResultSet> rs(stmt->executeQuery("SELECT 1"));
                return true;
            }
            catch (const sql::SQLException& e)
            {
                LOG_ERROR << "Ping failed: " << e.what();
                return false;
            }
        }
        //先判断连接是否可用再探活
        bool DbConnection::isValid()
        {
            std::lock_guard<std::mutex> lock(mutex_);
            try
            {
                if (!conn_) return false;
                std::unique_ptr<sql::Statement> stmt(conn_->createStatement());
                //execute 是否有结果集 任意（SELECT/INSERT/UPDATE/DDL）
                stmt->execute("SELECT 1");
                return true;
            }
            catch (const sql::SQLException&)
            {
                return false;
            }
        }
        /*
        bool DbConnection::isValid(bool logOnFailure = false)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!conn_) return false;

            try
            {
                std::unique_ptr<sql::Statement> stmt(conn_->createStatement());
                std::unique_ptr<sql::ResultSet> rs(stmt->executeQuery("SELECT 1"));
                return true;
            }
            catch (const sql::SQLException& e)
            {
                if (logOnFailure)
                    LOG_ERROR << "Connection check failed: " << e.what();
                return false;
            }
        }
        */
       //持锁
        void DbConnection::reconnect()
        {
            std::lock_guard<std::mutex> lock(mutex_);
            reconnectInternal();
        }
        //不持锁
        void DbConnection::reconnectInternal()
        {
            try
            {
                if (conn_)//如果已有连接
                {
                    conn_->reconnect();// 复用现有 Connection 对象（sql对象），让驱动重连
                }
                else
                {   //拿到一个单例的MySQL驱动指针，重新创建连接
                    sql::mysql::MySQL_Driver* driver = sql::mysql::get_mysql_driver_instance();
                    conn_.reset(driver->connect(host_, user_, password_));
                    conn_->setSchema(database_);
                }
            }
            catch (const sql::SQLException& e)
            {
                LOG_ERROR << "Reconnect failed: " << e.what();
                throw DbException(e.what());
            }
        }
        /*
        cleanup() 是连接归还前的复位：加锁后检查 autoCommit，如果是手动事务模式，
        先 rollback() 回滚未提交修改，再 setAutoCommit(true) 恢复自动提交
        （顺序不能反，否则会隐式提交）。
        */
        void DbConnection::cleanup()
        {
            std::lock_guard<std::mutex> lock(mutex_);
            try
            {
                if (conn_)
                {
                    // 确保所有事务都已完成
                    if (!conn_->getAutoCommit())//如果是手动模式
                    {
                        conn_->rollback();//回滚，把执行了但是没有提交的修改撤回
                        conn_->setAutoCommit(true);//设置为自动模式
                    }
                }
            }
            catch (const std::exception& e)
            {
                LOG_WARN << "Error cleaning up connection: " << e.what();
                try
                {
                    reconnectInternal();
                }
                catch (...)
                {
                    // 忽略重连错误
                }
            }
        }

    } // namespace db
} // namespace http
