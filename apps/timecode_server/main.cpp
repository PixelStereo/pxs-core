// A timecode server: see timecode_server.h for what it publishes.
#include "timecode_server/timecode_server.h"

#include <cstdio>

int main(int argc, char **argv)
{
    const int status = pxs::apps::timecodeServer({argv + (argc > 0 ? 1 : 0), argv + argc});
    if (status == 2) std::fprintf(stderr, "usage: pxs-timecode-server %s", pxs::apps::kTimecodeServerUsage);
    return status;
}
