#ifndef HERMIT_TEST_CORE_CLI_TEST_SUPPORT_HPP
#define HERMIT_TEST_CORE_CLI_TEST_SUPPORT_HPP

#include <initializer_list>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

struct CommandLineArgs
{
    explicit CommandLineArgs(const std::vector<std::string>& args) : args_{ args } { BuildArgv(); }
    CommandLineArgs(std::initializer_list<std::string> args) : args_{ args.begin(), args.end() } { BuildArgv(); }
    CommandLineArgs(const CommandLineArgs&) = delete;
    CommandLineArgs(CommandLineArgs&&) = delete;
    CommandLineArgs& operator=(const CommandLineArgs&) = delete;
    CommandLineArgs& operator=(CommandLineArgs&&) = delete;
    int argc() const { return static_cast<int>(args_.size()); }
    char** argv() { return argv_.data(); }
private:
    void BuildArgv()
    {
        argv_.clear();
        argv_.reserve(args_.size() + 1);
        for (std::string& arg : args_) argv_.push_back(arg.data());
        argv_.push_back(nullptr);
    }
    std::vector<std::string> args_;
    std::vector<char*> argv_;
};

struct ScopedOstreamRedirect
{
    explicit ScopedOstreamRedirect(std::ostream& ostream) : ostream_{ ostream }, old_buf_{ ostream_.rdbuf(buffer_.rdbuf()) } {}
    ~ScopedOstreamRedirect() { ostream_.rdbuf(old_buf_); }
    ScopedOstreamRedirect(const ScopedOstreamRedirect&) = delete;
    ScopedOstreamRedirect(ScopedOstreamRedirect&&) = delete;
    ScopedOstreamRedirect& operator=(const ScopedOstreamRedirect&) = delete;
    ScopedOstreamRedirect& operator=(ScopedOstreamRedirect&&) = delete;
    std::string str() const { return buffer_.str(); }
private:
    std::ostream& ostream_;
    std::ostringstream buffer_;
    std::streambuf* old_buf_;
};

#endif
