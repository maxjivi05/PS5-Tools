DXVK's DXBC to SPIR-V translator (https://github.com/doitsujin/dxvk), taken from the copy in DroidDeck
(https://github.com/Droid-Deck/DroidDeck, app/src/main/cpp/thirdparty/dxbc, commit e29e8e1e4).
zlib licence, see LICENSE.md. This is an altered version:

- dxbc_guard.cpp and dxbc_guard.h are new: only plain compute shaders with in-range registers are translated.
- dxbc_reader, dxbc_decoder, dxbc_chunk_shex and dxbc_header check lengths, offsets and counts from the file.
- dxvk_vk_types.h replaces the Vulkan headers with the few constants the translator uses.
- CMakeLists.txt is rewritten.
