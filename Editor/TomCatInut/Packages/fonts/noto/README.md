# Noto Sans SC

The font file itself is checked in once, at [`Web/fonts/NotoSansSC-Regular.otf`](../../../../../Web/fonts/NotoSansSC-Regular.otf).
Every build (Windows premake, Linux CMake, Web) stages it into this
`Packages/fonts/noto/` directory of its output, next to this notice.

- Source: [notofonts/noto-cjk](https://github.com/notofonts/noto-cjk), `Sans/SubsetOTF/SC/NotoSansSC-Regular.otf`
- Version: 2.004 (SHA-256 `faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9`)
- License: SIL Open Font License 1.1, reproduced in [OFL.txt](OFL.txt)

The engine registers this file as the built-in font "Noto Sans SC (CJK Fallback)".
Select it as a TextRenderer or UIText Fallback Font to render Simplified Chinese,
Japanese kana and other CJK text. Like every built-in asset, it ships in a cooked
package only when a scene references it, which adds about 8 MB.
