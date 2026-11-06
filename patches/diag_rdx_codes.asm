bits 32
org 0x494580
%define REPORT 0x4944e0
%macro RDX 2            ; %1 = letter literal, %2 = code byte
    push eax
    push dword %1
    call REPORT
    add  esp, 8
    mov  ax, %2
    pop  esi
    ret
%endmacro
RDX '1', 0xE1
RDX '2', 0xE2
RDX '3', 0xE3
RDX '4', 0xE4
RDX '5', 0xE5
