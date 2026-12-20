# Collection feature coverage

| Variant | Implemented rules and difficulty |
|---|---|
| Klondike | Seven columns, alternating descending runs, king-only spaces, four suited foundations, top foundation card may return to tableau. Relaxed draws one. Classic draws three. Expert draws three and permits two redeals. |
| Spider | 104 cards, ten columns, five stock rows. Build descending sequences, transport contiguous suited runs, remove complete suited King–Ace sequences. Empty columns must be filled before a row deal. One, two or four suits. |
| FreeCell | Eight columns, four suited foundations, alternate-color sequences, empty-column spaces. Multi-card transfers respect free cells and available empty columns, excluding the destination. Four, three or two free cells. |
| Pyramid | Seven rows. Both children must be gone. Match two exposed ranks totaling thirteen or remove a king alone. Waste may pair with the tableau. Two, one or zero redeals. Clear the pyramid to win. |
| TriPeaks | Three overlapping peaks and a ten-card base. Remove an exposed card adjacent to the waste by rank, including Ace/King. The stock fans out below the peaks and deals from right to left into the waste. Levels reveal all cards, two bottom rows or only the bottom row. |

| Collection feature | Implementation and qualification |
|---|---|
| Home and playing surface | Original game thumbnails and four independent tabletops. Virtual layout adapts card spacing and column overlap. Per-monitor DPI-aware window, native fullscreen and large-print faces. |
| Input and motion | Drag exposed cards and valid runs even when no destination accepts them. Invalid drops spring back without changing the board or history. Tap to select and place, or use keyboard shortcuts. Native WM_TOUCH handles the primary contact. New and restarted deals animate in waves. Cards flip on reveal and glide from the release point. Undo and redo animate visible card changes. Motion can be disabled. |
| Hints and finish | Legal-move hints identify source and destination. Finish verifies a complete move sequence before playing it. The bounded search may return no plan on a solvable position. |
| Idle hints | After 20 seconds of inactivity on an active board, a gold halo marks a legal source and mint marks its destination. Reduced motion uses a steady highlight. Table Studio can disable suggestions for all games. |
| Results | Winning or exhausting all legal moves shows score, moves, active time when available, wins and best winning score for the difficulty. Play again uses a new random seed. Daily challenges replay the same deal. Main menu returns to the library. Undo remains available when history exists. |
| History and recovery | Every launch opens the library. Selecting the saved game restores its board or results and up to 48 undos per slot. Read failures preserve existing files. |
| Daily challenges | Local calendar date, variant and level select a repeatable deal. New deal switches to a random regular game and preserves the daily challenge. Daily win credit is deduplicated. Shuffles are not pre-solved. |
| Statistics and progression | Starts, wins and best winning score per variant. Collection ranks at 1, 5 and 25 wins. Three persistent achievement conditions. Undoing and replaying a victory cannot credit it twice. |
| Assets and audio | Two complete face sets, two backs, two table textures, five game images, three achievement images, two PCM sound cues and editable motion timing. |
| Offline native deployment | x86 and AMD64, static C++ runtime, native GDI+ rendering. No account or remote service. |

See PROGRESS.md and the architecture-specific CTest logs for executed coverage. Mixed-monitor transitions and physical touch hardware require device qualification.



## Experience and customization

| Feature | Behavior |
|---|---|
| Table Studio | Native, keyboard-operable modal controls and a combined visual preview. Four complete face decks, 26 backs and four tables can be combined independently. |
| Appearance | Dark and light collection chrome, three card sizes, large-print faces, keyboard focus outlines, three movement speeds, reduced motion and optional victory particles. Dialog controls follow the system theme. |
| Deals | Random seeds, unsigned numbered seeds, exact restart, deterministic daily slots and level-dependent rules in all five games. |
| History | Up to 48 reversible actions per slot. Redo survives restart. Playing a different move drops that redo branch. |
| Advice | Legal, ranked one-ply suggestions. Safe foundation moves are restricted to Klondike and FreeCell. The existing bounded finish command runs a verified legal sequence. |
| Records | Started games, wins, best score, fewest winning moves, current and longest streak per game. Separate daily win count and local milestone tiers. |
| Sound | Eleven replaceable event cues. Separate gameplay and interface channels, master gain and mute. Windows XAudio2 playback runs asynchronously. |
| Rendering | Cached scene and drag surfaces retained. Static selection updates only the affected rectangles. Theme changes decode on a worker and enter the renderer as one generation. |

Known limits include heuristic hints, no solvability guarantee for numbered deals, and no UI Automation provider for individual canvas cards. System controls in the settings and records dialogs expose native keyboard semantics. Physical touch, assistive-technology narration, acoustic output and monitor scanout require device-level qualification. Art integration rights are documented in ASSET-INVENTORY.md.

The library identifies resumable deals and completed challenges. F1 opens an illustrated guide at the current game. H cycles exact placement hints. M or double-click places an unrestricted selection only when a safe promotion or unique occupied tableau destination exists. Completion offers replay or the daily library.

Collection records cover all five games at Relaxed, Classic and Expert. The All difficulties view retains previous totals and displays the fastest measured win across levels. Missing times display a dash.

All five games include a multi-move practice board in the Table guide. Exercises use the production rules, current card faces, native keyboard-operable pile buttons, retry feedback and replay.

Each game has a second, interactive strategy lesson. Sixteen guided decisions demonstrate opening columns, keeping suited runs mobile, conserving cells, choosing between duplicate partners and planning a waste chain. Each step explains its tactical benefit.
