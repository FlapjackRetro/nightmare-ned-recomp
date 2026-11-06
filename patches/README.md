# Diagnostic patches

NASM sources (`nasm -f bin`) of the patches used to find where the retail exe
fails. Each was assembled into the zero padding at the end of `.text`
(`0x494430`...`0x494600`), with `.text`'s VirtualSize raised to `0x93600`.

| File | What it did |
|---|---|
| `diag_gates.asm` | a message box at each silent exit in `WinMain` (gates A-K) |
| `diag_rdx_codes.asm` | the full RDX error code from each step of `0x488690` |
| `diag_setdest_guard.asm` | hook `dmix!objSetDestination` through the IAT; report and skip a null object |

These are kept as a record. The recomp replaces them with real fixes.
