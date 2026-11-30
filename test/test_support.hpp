#ifndef HERMIT_TEST_SUPPORT_HPP
#define HERMIT_TEST_SUPPORT_HPP

#include <chrono>
#include <initializer_list>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <gmock/gmock.h>

#include "llm.hpp"
#include "tcp.hpp"

struct commandline_args
{
    explicit commandline_args(const std::vector<std::string>& args) : args_{ args } { build_argv(); }
    commandline_args(std::initializer_list<std::string> args) : args_{ args.begin(), args.end() } { build_argv(); }
    commandline_args(const commandline_args&) = delete;
    commandline_args(commandline_args&&) = delete;
    commandline_args& operator=(const commandline_args&) = delete;
    commandline_args& operator=(commandline_args&&) = delete;
    int argc() const { return static_cast<int>(args_.size()); }
    char** argv() { return argv_.data(); }
private:
    void build_argv()
    {
        argv_.clear();
        argv_.reserve(args_.size() + 1);
        for (std::string& arg : args_) argv_.push_back(arg.data());
        argv_.push_back(nullptr);
    }
    std::vector<std::string> args_;
    std::vector<char*> argv_;
};

struct scoped_ostream_redirect
{
    explicit scoped_ostream_redirect(std::ostream& ostream) : ostream_{ ostream }, old_buf_{ ostream_.rdbuf(buffer_.rdbuf()) } {}
    ~scoped_ostream_redirect() { ostream_.rdbuf(old_buf_); }
    scoped_ostream_redirect(const scoped_ostream_redirect&) = delete;
    scoped_ostream_redirect(scoped_ostream_redirect&&) = delete;
    scoped_ostream_redirect& operator=(const scoped_ostream_redirect&) = delete;
    scoped_ostream_redirect& operator=(scoped_ostream_redirect&&) = delete;
    std::string str() const { return buffer_.str(); }
private:
    std::ostream& ostream_;
    std::ostringstream buffer_;
    std::streambuf* old_buf_;
};

class MockLlmBackendParameters : public hermit::LlmBackendParameters
{
public:
    MOCK_METHOD(nlohmann::json, GetRequestForCompletions, (std::string_view, int), (const, override));
    MOCK_METHOD(std::string, ParseResponseForCompletions, (const std::string&), (const, override));
    MOCK_METHOD(nlohmann::json, GetRequestForTokenCount, (std::string_view), (const, override));
    MOCK_METHOD(int, ParseResponseForTokenCount, (const std::string&), (const, override));
    MOCK_METHOD(nlohmann::json, GetRequestForChatCompletions, (const nlohmann::json&), (const, override));
    MOCK_METHOD(std::string, ParseResponseForChatCompletions, (const std::string&), (const, override));
    MOCK_METHOD(int, GetMaxTokens, (), (const, override));
    MOCK_METHOD(int, GetTruncationLength, (), (const, override));
};

class MockHttpTransport
{
public:
    MOCK_METHOD(MockHttpTransport&, expires_after, (std::chrono::seconds), ());
    MOCK_METHOD(void, Connect, (std::string_view, std::string_view), ());
    MOCK_METHOD(hermit::Tcp::Response, PerformRequest, (const hermit::Tcp::Request&), ());
};

#endif
