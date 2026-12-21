LSFG 3.1 and LSFG 4 shader chains, taken from DroidDeck (https://github.com/Droid-Deck/DroidDeck,
app/src/main/cpp/framegen/lsfg, commit e29e8e1e4). The chains run shaders from the user's own copy of
Lossless.dll or lsfg-vk.dll; no shader from either is included here.

- LSFG 3.1, DLL reader and shader cache: Camille LaVey / the Eden Emulator Project, following lsfg-vk by PancakeTAS.
  GPL-3.0-or-later.
- LSFG 4 chain (chain/lsfg4_chain): ARMSX3 by jpolo1224. GPL-2.0-or-later, used here under GPL-3.0.
- Ports for WinNative and DroidDeck: maxjivi05.

LICENSE is the GPL-3.0 text. Changes from the DroidDeck copy, made in 2026:

- shaders/lsfg_spirv and the layered part of chain/lsfg4_chain are new. They read the SPIR-V in Lossless Scaling 3.2.2
  and in lsfg-vk.dll 3.3, whose ids were matched by shader interface and by the table in lsfg-vk's library.cpp. No
  lsfg-vk code from its CC BY-NC-ND releases is used.
- chain/lsfg4_reduce.comp is new: lsfg-vk.dll has no colour pyramid shader.
- shaders/ (DLL reader, translator call, cache) needs no Android or Vulkan and has bounds, size and count checks,
  a checksum over the cache, progress and cancel.
- chain/ takes the phase of each generated frame as a number instead of a fixed multiplier, and loads Vulkan through
  vkGetInstanceProcAddr. The NPU, linear image, frame queue and logging code is removed.
