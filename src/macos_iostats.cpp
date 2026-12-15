#include "iostats.h"

iostats g_io_stats;

void getIoStats(iostats& io)
{
    io.per_second.read = -1.0f;
    io.per_second.write = -1.0f;
}
