#include "command_line_network_options_internal.hpp"

#include <limits>
#include <string>
#include <boost/program_options.hpp>

#include "config.hpp"

namespace hermit::command_line::detail
{
    boost::program_options::options_description MakeNetworkOptions(Config& cfg)
    {
        namespace po = boost::program_options;

        po::options_description network_options("ネットワーク");
        network_options.add_options()
            ("network-connect-timeout", po::value(&cfg.timeout_connect)->default_value(10)->notifier(
                [&cfg](unsigned int value)
                {
                    constexpr unsigned int max_timeout_seconds{ static_cast<unsigned int>(std::numeric_limits<int>::max() / 1000) };
                    if (value == 0 || value > max_timeout_seconds)
                    {
                        throw po::validation_error(po::validation_error::invalid_option_value,
                            "network-connect-timeout", std::to_string(value));
                    }
                    cfg.timeout_connect = value;
                }), "TCP 接続確立のタイムアウト秒数。1..2147483 (既定値: 10)")
            ("network-request-timeout", po::value(&cfg.timeout_request)->default_value(300)->notifier(
                [&cfg](unsigned int value)
                {
                    constexpr unsigned int max_timeout_seconds{ static_cast<unsigned int>(std::numeric_limits<int>::max() / 1000) };
                    if (value == 0 || value > max_timeout_seconds)
                    {
                        throw po::validation_error(po::validation_error::invalid_option_value,
                            "network-request-timeout", std::to_string(value));
                    }
                    cfg.timeout_request = value;
                }), "HTTP/WebSocket 要求の timeout 秒数。1..2147483 (既定値: 300)")

            ;

        return network_options;
    }
}
