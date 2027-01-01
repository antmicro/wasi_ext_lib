# SPDX-License-Identifier: Apache-2.0
bin_dir := bin
third_party_dir := third_party
ar = ${WASI_SDK_PATH}/bin/ar
cc = ${WASI_SDK_PATH}/bin/clang

all: wasi_ext_lib c_sup

wasi_ext_lib: wasi_ext_lib.o json.o termios.o wasi-sdk-path
	$(ar) rcs $(bin_dir)/libwasi_ext_lib.a $(bin_dir)/wasi_ext_lib.o $(bin_dir)/json.o $(bin_dir)/termios.o

wasi_ext_lib.o: $(bin_dir) wasi-sdk-path
	$(cc) $(CFLAGS) -I $(third_party_dir) -O -c wasi_ext_lib.c -o $(bin_dir)/wasi_ext_lib.o

json.o: $(bin_dir) wasi-sdk-path
	$(cc) $(CFLAGS) -O -c $(third_party_dir)/json/json.c -o $(bin_dir)/json.o

termios.o: $(bin_dir) wasi-sdk-path
	$(cc) $(CFLAGS) -I . -I $(third_party_dir) -O -c $(third_party_dir)/termios/termios.c -o $(bin_dir)/termios.o

c_sup: wasi_c_sup.o wasi-sdk-path
	$(ar) rcs $(bin_dir)/libwasi_c_sup.a $(bin_dir)/wasi_c_sup.o

wasi_c_sup.o: $(bin_dir) wasi_ext_lib.o wasi-sdk-path
	$(cc) $(CFLAGS) -D_WASI_EMULATED_SIGNAL -Wno-macro-redefined -I . -I $(third_party_dir) -I $(third_party_dir)/wasi_c_sup/include -O -c $(third_party_dir)/wasi_c_sup/wasi_c_sup.c -o $(bin_dir)/wasi_c_sup.o

# A directory with the library, its headers and the configuration file of clang
wasi_posix_out := $(bin_dir)/wasi_posix

# The JSON functions get a prefix, because programs can have functions with the
# same names
json_functions := append_element append_member check decode delete encode \
	encode_string find_element find_member first_child mkarray mkbool mknull \
	mknumber mkobject mkstring prepend_element prepend_member \
	remove_from_parent stringify validate
json_prefix := $(foreach f,$(json_functions),-Djson_$(f)=wasi_ext_json_$(f))

# Variants of the library: the default one, `fork` for programs that are converted
# with wasm-opt, `threads`, and both together. The conversion can not process the
# new exception instructions, wasm-opt adds them after it.
wasi_posix_lib_flags := -Wno-macro-redefined -Wno-unused-result
wasi_posix_fork_config := -e 's/legacy-eh=false/legacy-eh=true/' \
	-e '$$a $$-Wl,--wrap=__main_void'
wasi_posix_threads_config := -e '$$a --target=wasm32-wasip1-threads\n-pthread' \
	-e '$$a -Wl,--max-memory=1073741824\n$$-Wl,--import-memory,--export-memory' \
	-e '$$a $$-Wl,--wrap=__wait\n$$-Wl,--wrap=__wasilibc_futex_wait' \
	-e '$$a $$-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free' \
	-e '$$a $$-Wl,--wrap=aligned_alloc,--wrap=posix_memalign'

# $(1): suffix of the names, $(2): options of sed for the configuration file,
# $(3): target, $(4): sources
define wasi_posix_variant
	mkdir -p $(wasi_posix_out)/lib$(1)
	sed -e 's#<CFGDIR>/lib$$#<CFGDIR>/lib$(1)#' $(2) wasi_posix/wasi_posix.cfg >$(wasi_posix_out)/wasi_posix$(subst -,_,$(1)).cfg
	set -e; cd $(wasi_posix_out)/lib$(1); \
	cc="$(cc) --target=$(3) $(if $(findstring threads,$(3)),-pthread) $(CFLAGS)"; src=$(CURDIR); \
	for f in $(4); do \
		$$cc --config=../wasi_posix$(subst -,_,$(1)).cfg -fno-sanitize-coverage=func,trace-pc \
			$(wasi_posix_lib_flags) -Os -c $$src/wasi_posix/$$f.c -o $$f.o; \
	done; \
	$$cc $(json_prefix) -I $$src/$(third_party_dir) -O -c $$src/wasi_ext_lib.c -o wasi_ext_lib.o; \
	$$cc $(json_prefix) -O -c $$src/$(third_party_dir)/json/json.c -o json.o; \
	$$cc -I $$src -I $$src/$(third_party_dir) -O -c $$src/$(third_party_dir)/termios/termios.c -o termios.o; \
	$(ar) rcs libwasi_posix.a $(addsuffix .o,$(4)); \
	$(ar) rcs libwasi_ext_lib.a wasi_ext_lib.o json.o termios.o; \
	rm *.o
endef

# Shared libraries: ld-jswasi.so is a program with the complete C and C++ library
# and the dynamic linker, and lib-dynamic has the file to link with it
wasi_posix_sysroot = $(WASI_SDK_PATH)/share/wasi-sysroot/lib/wasm32-wasip1-threads
wasi_posix_dynamic_config := \
	-e '$$a -fPIC\n-fvisibility=default\n-D__WASI_POSIX_DYNAMIC__' \
	-e '/^\$$/d' -e '/^-L/d'

define wasi_posix_dynamic
	mkdir -p $(wasi_posix_out)/lib-dynamic
	install -m 755 wasi_posix/wasi-posix-dylink $(wasi_posix_out)/
	sed $(wasi_posix_dynamic_config) wasi_posix/wasi_posix.cfg >$(wasi_posix_out)/wasi_posix_dynamic.cfg
	sed 's/legacy-eh=false/legacy-eh=true/' $(wasi_posix_out)/wasi_posix_dynamic.cfg >$(wasi_posix_out)/wasi_posix_dynamic_fork.cfg
	set -e; cd $(wasi_posix_out)/lib-dynamic; \
	$(cc) --target=wasm32-wasip1-threads -pthread $(CFLAGS) -O -fPIC -c $(CURDIR)/wasi_posix/unwind_part.c -o unwind_part.o; \
	$(ar) rcs libunwind_part.a unwind_part.o; \
	../wasi-posix-cc --dynamic --fork $(CFLAGS) $(wasi_posix_lib_flags) -Os -c $(CURDIR)/wasi_posix/forkpty.c -o forkpty.o; \
	$(ar) rcs libforkpty.a forkpty.o; \
	$(cc) --target=wasm32-wasip1-threads -pthread $(CFLAGS) --config=../wasi_posix_threads.cfg \
		-fno-sanitize-coverage=func,trace-pc $(wasi_posix_lib_flags) -DWASI_POSIX_DYNAMIC -Os \
		$(CURDIR)/wasi_posix/dl.c $(CURDIR)/wasi_posix/wasi_posix.c $(CURDIR)/wasi_posix/forkpty.c -o dl.o \
		-Wl,--strip-debug,--allow-multiple-definition,--export-all,--export-table,--growable-table \
		-Wl,--whole-archive ../lib-threads/libwasi_ext_lib.a \
		$(addprefix $(wasi_posix_sysroot)/lib,c.a m.a setjmp.a wasi-emulated-mman.a wasi-emulated-process-clocks.a wasi-emulated-getpid.a) \
		$(addprefix $(wasi_posix_sysroot)/eh/lib,c++.a c++abi.a unwind.a) \
		$$($(cc) --target=wasm32-wasip1-threads -print-libgcc-file-name) -Wl,--no-whole-archive; \
	printf '__c_longjmp\n__cpp_exception\n' >tags.txt; \
	../wasi-posix-dylink stub dl.o ld-jswasi.so; \
	../wasi-posix-dylink table dl.o dl.o; \
	$${WASM_OPT:-wasm-opt} --enable-threads --enable-exception-handling --enable-reference-types \
		--enable-bulk-memory --enable-sign-ext --enable-mutable-globals \
		--enable-nontrapping-float-to-int --enable-multivalue --enable-extended-const \
		--pass-arg=max-func-params@32 --fpcast-emu -O2 dl.o -o ../ld-jswasi.so; \
	chmod +x ../ld-jswasi.so; rm *.o
endef

wasi_posix: $(bin_dir) wasi-sdk-path
	rm -rf $(wasi_posix_out)
	mkdir -p $(wasi_posix_out)/include/third_party
	cp -r wasi_posix/include $(wasi_posix_out)/
	install -m 755 wasi_posix/wasi-posix-cc $(wasi_posix_out)/
	cp wasi_ext_lib.h $(wasi_posix_out)/include/
	cp -r $(third_party_dir)/termios $(third_party_dir)/json $(wasi_posix_out)/include/third_party/
	$(call wasi_posix_variant,,,wasm32-wasip1,wasi_posix forkpty)
	$(call wasi_posix_variant,-fork,$(wasi_posix_fork_config),wasm32-wasip1,wasi_posix forkpty fork)
	$(call wasi_posix_variant,-threads,$(wasi_posix_threads_config),wasm32-wasip1-threads,wasi_posix forkpty)
	$(call wasi_posix_variant,-threads-fork,$(wasi_posix_threads_config) $(wasi_posix_fork_config),wasm32-wasip1-threads,wasi_posix forkpty fork)

# This one needs wasm-opt also
wasi_posix_dynamic: wasi_posix
	$(call wasi_posix_dynamic)

.PHONY: wasi_posix wasi_posix_dynamic

clean: $(bin_dir)
	rm -rf $(bin_dir)

$(bin_dir):
	mkdir $(bin_dir)

wasi-sdk-path:
ifndef WASI_SDK_PATH
	$(error WASI_SDK_PATH is undefined)
endif
