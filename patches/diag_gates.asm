; Diagnostic stubs for NITENED.EXE (Nightmare Ned), placed in .text slack.
; Each gate stub reports "<gate letter> + eax" via MessageBoxA, then continues
; to the original branch target so behaviour is otherwise unchanged.
bits 32
org 0x494430

%define wsprintfA   0x52a614
%define MessageBoxA 0x52a62c
%define EXIT_FAIL   0x446413
%define QUIT_FLAG   0x4463e9
%define WM_QUIT_TGT 0x4463f6

%macro GATE 3           ; %1 = label, %2 = letter literal, %3 = continue target
stub_%1:
    push eax
    push dword %2
    call report
    add  esp, 8
    jmp  %3
%endmacro

GATE A, 'A', EXIT_FAIL
GATE B, 'B', EXIT_FAIL
GATE C, 'C', EXIT_FAIL
GATE D, 'D', EXIT_FAIL
GATE E, 'E', EXIT_FAIL
GATE F, 'F', EXIT_FAIL
GATE G, 'G', EXIT_FAIL
GATE H, 'H', EXIT_FAIL
GATE I, 'I', EXIT_FAIL
GATE J, 'J', QUIT_FLAG
GATE K, 'K', WM_QUIT_TGT

; report(char gate, uint32 code)  -- cdecl, preserves ebx/esi/edi/ebp
report:
    push ebp
    mov  ebp, esp
    sub  esp, 0x80
    push dword [ebp+0xc]        ; code
    push dword [ebp+0x8]        ; gate letter
    push fmt
    lea  eax, [ebp-0x80]
    push eax
    call [wsprintfA]
    add  esp, 0x10
    push 0x30                   ; MB_ICONWARNING
    push title
    lea  eax, [ebp-0x80]
    push eax
    push 0
    call [MessageBoxA]
    mov  esp, ebp
    pop  ebp
    ret

title: db "Nightmare Ned diagnostic", 0
fmt:   db "Startup stopped at gate %c (code %08X)", 0
