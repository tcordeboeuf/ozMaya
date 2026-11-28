#pragma once
#include <windows.h>
#include <embedder/embedder.h>

// embedder.dll: the neutral embedder (oz_embed_*) the tEmbedder deformer calls
namespace embedder_loader
{
    extern HMODULE s_hLib;

    extern decltype(&oz_embed_create)       create;
    extern decltype(&oz_embed_destroy)      destroy;
    extern decltype(&oz_embed_needs_bind)   needs_bind;
    extern decltype(&oz_embed_bind)         bind;
    extern decltype(&oz_embed_deform)       deform;

    inline void unload()
    {
        if (s_hLib) { FreeLibrary(s_hLib); s_hLib = nullptr; }
        create      = nullptr;
        destroy     = nullptr;
        needs_bind  = nullptr;
        bind        = nullptr;
        deform      = nullptr;
    }

    inline bool load(const wchar_t* dll_path)
    {
        s_hLib = LoadLibraryExW(dll_path, nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!s_hLib) return false;

#define LOAD_FN(name, sym) \
        name = reinterpret_cast<decltype(name)>(GetProcAddress(s_hLib, sym)); \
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
