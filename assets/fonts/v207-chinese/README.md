# Spirit 2.0.7 small Chinese font

The 14 px font retains the previous glyph repertoire, covers GB2312 Hanzi levels 1 and 2 and the Big5 primary Hanzi block, and keeps the original 20 px font separate. The original repertoire plus punctuation uses 2-bit antialiasing. The additional glyphs use LVGL's 1-bit fallback to fit in the 4 MiB application partition. Both bitmaps are uncompressed for direct rendering from flash.

Regenerate both files with Python 3, Node.js, and lv_font_conv 1.5.3.

```text
python tools/generate_font_zh14.py --source-font <NotoSansCJKsc-Regular.otf> --converter <lv_font_conv.js>
```

The generator checks the source file's SHA-256 and requires every requested glyph to be present. The input is [Noto Sans CJK SC Regular](https://github.com/notofonts/noto-cjk/blob/f8d157532fbfaeda587e826d4cd5b21a49186f7c/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf) under the [SIL Open Font License 1.1](../../../LICENSES/NotoSansCJK-OFL.txt).
