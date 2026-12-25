; Every export added by rui_adapter.py is "lea r10, Record / jmp ResourceRetailRuiEntry1".
; This passes the Record on as the 5th argument.
extern resourceRetailDispatch:proc

.code
ResourceRetailRuiEntry1 proc frame
    sub rsp, 38h
    .allocstack 38h
    .endprolog
    mov [rsp + 20h], r10
    call resourceRetailDispatch
    add rsp, 38h
    ret
ResourceRetailRuiEntry1 endp
end
