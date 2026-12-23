#include "runtime.hpp"

#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char** argv)
{
#ifdef _WIN32
    // Preserve binary responses when stdout is redirected to a file or pipe.
    if (_setmode(_fileno(stdout), _O_BINARY) == -1)
    {
        return 1;
    }
#endif
    return hermit::NowideMain(argc, argv);
}
