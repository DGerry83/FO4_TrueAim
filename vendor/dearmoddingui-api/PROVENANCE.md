# DearModdingUI-API provenance

- Repository: `https://github.com/Dear-Modding-FO4/DearModdingUI-API`
- Upstream commit: `acabd633c9d3b9c774247c635b6fe2a22f9807ea`
- Integration: raw C ABI only; no ImGui, CommonLibF4, or host-DLL link dependency
- License: GPL-3.0; see `LICENSE`

Files downloaded verbatim from `include/DearModdingUI/` at that repository's current main revision:

| File | SHA-256 |
|------|---------|
| `API.h` | `8019f0358f3af714b87bab57019f2580e5eb008d3971178283416d2106740919` |
| `CUIAPI.h` | `2f42324b26ed8d4fc9ad9ba5cbd189b0a6d196874d0b845c81d8a962c296bae3` |
| `LICENSE` | `605e9047a563c5c8396ffb18232aa4304ec56586aee537c45064c6fb425e44ad` |

`TrueAim.vcxproj` adds `vendor/dearmoddingui-api/include` to the compiler search path. The client registers through `DMUI_GetAPI` resolved at runtime from `DearModdingUI.dll` and negotiates the highest supported ABI minor through 2.2.
