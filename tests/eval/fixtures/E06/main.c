#include <stdio.h>
#include "mods.h"

int main(void)
{
    printf("INGEST_BATCH=%d\n", ingest_limit());
    printf("FILTER_WINDOW=%d\n", filter_limit());
    printf("ROUTER_HOPS=%d\n", router_limit());
    printf("CACHE_TTL_S=%d\n", cache_limit());
    printf("AUDIT_KEEP=%d\n", audit_limit());
    printf("EXPORT_CHUNK=%d\n", export_limit());
    return 0;
}
