/* Minimal stdio stub for the wasm host test; the GenXML packers only need the
 * header to exist (they do not call stdio). */
#ifndef ZARQAA_WASM_STDIO_H
#define ZARQAA_WASM_STDIO_H
typedef struct _FILE FILE;
#endif
