# Functional parity

The acceptance baseline covers desktop workflows documented for Windows Calculator. The reference describes immediate standard arithmetic, scientific precedence, fixed-width programmer operations, date arithmetic, history, memory and conversion. Its retail graph engine and exchange-rate service are proprietary. Orosi implements graph sampling locally and uses dated ECB rates. [Microsoft Calculator](https://github.com/microsoft/calculator#features) [ECB reference rates](https://www.ecb.europa.eu/stats/policy_and_exchange_rates/euro_reference_exchange_rates/html/index.en.html)

| Area | Delivered behavior | Validation |
|---|---|---|
| Standard | Arithmetic keypad, immediate operator feedback, left-to-right chains, relative percentages, repeated equals, sign, reciprocal, square, root, clear-entry and backspace | Chained arithmetic, percentage and repeat-equals fixtures |
| Scientific | Precedence, grouping, implicit multiplication, right-associative powers, factorial, trig and inverse functions, hyperbolic functions, three angle units, logarithms, roots, rounding and statistics | Identities, domain errors, precedence, cardinal angles, extreme magnitudes and precision |
| Numeric backends | Default build combines bounded exact GMP fractions with 256-bit MPFR. IEEE variants use binary64. Both compile the original scientific backend functions as C++ | Cross-backend fixtures, exact rational cancellation, binary64 limits and invalid inputs |
| Programmer | Binary, octal, decimal, hexadecimal, 8/16/32/64-bit words, exact bit patterns, two’s-complement division, wraparound, boolean operations, arithmetic/logical shifts, rotates and bit editor | Maximum word values, negative division, sign extension, rotation, overflow and UI bit changes |
| Graphing | Four overlays, adjustable parameter, explicit functions, vertical lines, implicit relations, inequalities, zoom, pan, pointer trace, sampled range, estimated zeros and clipboard bitmap | Root and pole checks, implicit disk boundaries, shaded cells, invalid-plot rollback and native GUI actions |
| Dates | Differences in days and calendar years/months/days, signed intervals, end-of-month clamping, leap years and calendar pickers | Century boundaries, leap days, date overflow and both UI operations |
| Unit conversion | 185 inherited entries, 12 data units and four cooking units across 14 offline dimensions, plus a dated exchange-rate dimension | Every inherited/new unit formula round-tripped. Independent reference values checked for area, length, temperature and volume |
| Currency | Fixed historical euro conversions, embedded dated ECB observations, user-initiated HTTPS refresh and per-user cache | Feed direction, malformed input, duplicates checked during import, zero rates, dated display and live retrieval |
| History and memory | Bounded session collections, context-aware history recall, item removal, memory store/recall/add/subtract/clear | Real-window calculations followed by recall, clipboard transfer, memory arithmetic and clearing |
| Native UI | Resizable wide and narrow layouts, light/dark/system themes, high-contrast override, topmost toggle, native accessible controls, graph description, keyboard entry and focus indicators | Real processes driven through Win32 controls, MSAA name inspected, per-monitor DPI messages at 96/144/192 |
| Localization and compatibility | Original locale resources linked for 30 languages. Existing menu and unit translations drive the modern UI. New controls use English or Spanish. Windows GUI binaries retain calc.exe, Orosi artwork, manifest and version resources | All 30 baseline dialog languages enumerated in each PE. x64 and x86 binaries run on the test host |

## Limits of the comparison

Exact basic arithmetic is bounded to 16,384 combined numerator/denominator bits in the MPFR edition. Scientific functions are rounded at 256 bits and the ordinary fractional display uses 40 significant digits. IEEE output follows double precision. Graph intersections with the horizontal axis and implicit boundaries are numerical approximations. The accessible graph summary describes samples and detected zeros.

Live currency coverage depends on the ECB feed. History and memory are session-scoped. New features have partial translation coverage outside English and Spanish. The tests establish the workflows above. Exhaustive equivalence to every retail behavior, parity with Microsoft's proprietary symbolic graph analysis, human screen-reader usability and performance on physical legacy machines remain unverified.

## Compact window

Standard opens at 432 × 570 device-independent pixels when the work area permits. A right-aligned display, six keypad rows and a separate memory strip share the calculator surface. The mode menu selects all six modes. The options menu offers copy, paste and appearance settings. History and memory share a drawer below 700 logical client pixels and a side panel at larger widths.

Mode changes update the keypad captions and geometry before presenting the new layout. Child windows use native double-buffered painting. The existing six-mode UI tests exercise the same controls across the three builds.
