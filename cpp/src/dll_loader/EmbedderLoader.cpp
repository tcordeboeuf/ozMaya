#include "dll_loader/EmbedderLoader.h"

namespace embedder_loader
{
    oz_dl::Handle s_hLib = nullptr;

    decltype(&oz_embed_create)       create      = nullptr;
    decltype(&oz_embed_destroy)      destroy     = nullptr;
    decltype(&oz_embed_needs_bind)   needs_bind  = nullptr;
    decltype(&oz_embed_bind)         bind        = nullptr;
    decltype(&oz_embed_deform)       deform      = nullptr;
}
