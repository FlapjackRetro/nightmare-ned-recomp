bits 32
org 0x494430
%define IAT_SETDEST 0x52a6d4
%define SAVE        0x529f00      ; spare dwords in last mapped .data page
%define SHOWN       0x529f04
%define wsprintfA   0x52a614
%define MessageBoxA 0x52a62c

install:                          ; entered from WinMain prologue
    mov  eax, [IAT_SETDEST]
    mov  [SAVE], eax
    mov  dword [SHOWN], 0
    mov  dword [IAT_SETDEST], wrapper
    sub  esp, 0x5c                ; displaced prologue
    push ebx
    push ebp
    jmp  0x445f75

wrapper:                          ; stdcall objSetDestination(obj, dest)
    cmp  dword [esp+4], 0
    je   .bad
    jmp  [SAVE]
.bad:
    cmp  dword [SHOWN], 0
    jne  .quiet
    mov  dword [SHOWN], 1
    push ebp
    mov  ebp, esp
    sub  esp, 0x80
    push dword [ebp+4]            ; caller return address
    push fmt
    lea  eax, [ebp-0x80]
    push eax
    call [wsprintfA]
    add  esp, 12
    push 0x30
    push title
    lea  eax, [ebp-0x80]
    push eax
    push 0
    call [MessageBoxA]
    mov  esp, ebp
    pop  ebp
.quiet:
    mov  eax, 0xffffffff
    ret  8

title: db "Nightmare Ned diagnostic", 0
fmt:   db "Null RDX object passed to objSetDestination, called from %08X. Continuing (further cases silent).", 0
