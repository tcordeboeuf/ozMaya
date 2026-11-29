#pragma once
#include "OzDynLib.h"
#include <string>
#include <embedder/embedder.h>

// embedder.dll: the neutral embedder (oz_embed_*) the tEmbedder deformer calls
namespace embedder_loader
{
    extern oz_dl::Handle s_hLib;

    extern decltype(&oz_embed_create)       create;
    extern decltype(&oz_embed_destroy)      destroy;
    extern decltype(&oz_embed_needs_bind)   needs_bind;
    extern decltype(&oz_embed_bind)         bind;
    extern decltype(&oz_embed_deform)       deform;

    inline void unload()
    {
        if (s_hLib) { oz_dl::close(s_hLib); s_hLib = nullptr; }
        create      = nullptr;
        destroy     = nullptr;
        needs_bind  = nullptr;
        bind        = nullptr;
        deform      = nullptr;
    }

    inline bool load(const std::string& dll_path)
    {
        s_hLib = oz_dl::open(dll_path, oz_dl::Search::Default);
        if (!s_hLib) return false;

#define LOAD_FN(name, symbol) \
        name = reinterpret_cast<decltype(name)>(oz_dl::sym(s_hLib, symbol)); \
        if (!name) { unload(); return false; }

        LOAD_FN(create,     "oz_embed_create")
        LOAD_FN(destroy,    "oz_embed_destroy")
        LOAD_FN(needs_bind, "oz_embed_needs_bind")
        LOAD_FN(bind,       "oz_embed_bind")
        LOAD_FN(deform,     "oz_embed_deform")
#undef LOAD_FN

        return true;
    }
}
