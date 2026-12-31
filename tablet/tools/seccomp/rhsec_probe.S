.text
.align 2
.global rhsec_faccessat
.type rhsec_faccessat, %function
rhsec_faccessat:
    mov x8, #48
.global rhsec_faccessat_svc
rhsec_faccessat_svc:
    svc #0
    ret
.size rhsec_faccessat, .-rhsec_faccessat
