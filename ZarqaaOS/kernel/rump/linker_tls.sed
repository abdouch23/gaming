/^    data            PT_LOAD/a\
    tls             PT_TLS;
/Zero-initialized data \*\//i\
    /* TLS image (rump kernel code is compiled for %fs-relative TLS) */\
    .tdata : {\
        _tdata_start = .;\
        *(.tdata .tdata.*)\
        _tdata_end = .;\
    } :data :tls\
    .tbss : {\
        _tbss_start = .;\
        *(.tbss .tbss.*)\
        *(.tcommon)\
        _tbss_end = .;\
    } :data :tls\

