# Stands in for the Swift standard library's descriptor of Int8, which the probe references
# indirectly; the fixture is linked without the library.
        .section .rodata.stdlib_stub,"a"
        .p2align 2
        .globl "$ss4Int8VMn"
"$ss4Int8VMn":
        .long 0x11
        .long stub_module - .
        .long stub_int8 - .
        .long 0
        .long 0
        .long 0
        .long 0
stub_module:
        .long 0
        .long 0
        .long stub_swift - .
stub_swift:
        .asciz "Swift"
stub_int8:
        .asciz "Int8"
