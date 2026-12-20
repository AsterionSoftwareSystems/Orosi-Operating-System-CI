# Character Map parity

The reference is Windows Character Map on Windows 11 build 26100. The C++/ATL application retains the executable name and Orosi locale resources. The table records observable operations and the evidence available for each.

| Operation | Implementation | Verification |
|---|---|---|
| Browse a font | DirectWrite families, normal face, Unicode ranges and nonzero glyph IDs. The status shows visible and covered counts. | GUI suite selects Latin, emoji and CJK fonts. |
| Browse the glyph grid | Native virtual list view, scrolling, arrows and persistent enlarged preview. | Arrow movement and preview checked in the running PE. |
| Compose and copy | Select, double-click or Enter inserts into an editable Rich Edit control. Copy includes the composition with Unicode and RTF formats. | Button and keyboard insertion, surrogate-pair round trip, clipboard availability and exact Unicode payload checked. |
| Name and code-point search | Unicode 17 names and aliases, hexadecimal codes, literal glyphs, blocks and short or expanded general categories. | Emoji, category, block, face-name substring, missing surrogate and supplementary ideograph cases exercised. |
| Go to Unicode | Select a visible scalar and scroll it into view while retaining surrounding characters. | U+0041 jump followed by arrow and Enter. |
| Character sets and keystrokes | Unicode, installed Windows and DOS code pages, round-trip encoding filter, applicable ANSI Alt codes. | OEM filtering and persisted code page checked. Windows code-page list compared with installed reference resources. |
| Groups | Unicode block, general category, Han radical, Bopomofo, Pinyin, Hangul, Hiragana, Japanese radical and Shift-JIS subrange. | All seven East Asian group modes exercised on U+4E00. Unihan 17 supplies readings and radicals. Membership follows this data version. |
| Favorites and recent history | Bounded per-user collections, font-aware filtering, de-duplication and serialized writes between instances. | Add, remove, relaunch and interleaved edits from two running processes. |
| Native appearance | System, light and dark modes, high-contrast override, v6 controls and scalable layout. | Light/dark grid colors compared, native dark window inspected, DPI messages exercised at 96, 144 and 192. |
| Keyboard and accessibility | Native dialog tab order, access keys, standard accessible list, selection descriptions, preview and status notifications. | MSAA child enumeration, arrows and Enter exercised. Screen-reader speech quality requires human acceptance. |
| Locales | 32 dialog languages from the combined sources, including RTL layout for Hebrew. New additions use English fallback. | All 32 linked locale resources counted. Original locale sources retained. |
| Compatibility and packaging | Windows GUI PE named charmap.exe, x86 and x64, icon, version metadata, embedded manifest and static CRT. | Both architectures executed on Windows 11 x64. PE resources and the scalar data tables inspected. |

The GUI and resource suites cover the operations above. Exact equivalence across every font, code page and reading, physical monitor transitions, assistive-technology combinations and legacy Windows installations remains unverified.
