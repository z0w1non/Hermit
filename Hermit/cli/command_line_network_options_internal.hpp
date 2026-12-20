#ifndef HERMIT_COMMAND_LINE_NETWORK_OPTIONS_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_NETWORK_OPTIONS_INTERNAL_HPP

namespace boost::program_options { class options_description; }
namespace hermit { struct Config; }

namespace hermit::command_line::detail
{
    boost::program_options::options_description MakeNetworkOptions(Config& cfg);
}

#endif
