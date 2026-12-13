#include "internal.h"

extern "C" {

// ---- WebSocket ----

char *pxs_websocket_accept_key(const char *key)
{
    if (!key) return nullptr;
    try {
        return duplicate(core::websocket::acceptKey(key));
    } catch (...) {
        return nullptr;
    }
}

} // extern "C"
