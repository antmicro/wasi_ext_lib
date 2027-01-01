/*
 * Copyright (c) 2026 Antmicro <www.antmicro.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/* The compiler uses this thread-local variable in each function that catches
 * C++ exceptions, and a shared library can not use one of another module. So
 * each module has this part of libunwind. */
#include <stdint.h>
#include <unwind.h>

#define HIDDEN __attribute__((visibility("hidden")))

HIDDEN _Thread_local struct {
    uintptr_t landing_pad, data, selector;
} __wasm_lpad_context;

_Unwind_Reason_Code __gxx_personality_wasm0(int, _Unwind_Action, uint64_t,
                                            _Unwind_Exception *,
                                            struct _Unwind_Context *);

HIDDEN _Unwind_Reason_Code _Unwind_CallPersonality(void *pointer) {
    _Unwind_Exception *exception = pointer;
    __wasm_lpad_context.selector = 0;
    return __gxx_personality_wasm0(1, _UA_SEARCH_PHASE, exception->exception_class,
                                   exception,
                                   (struct _Unwind_Context *)&__wasm_lpad_context);
}
