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

wasi_posix: $(bin_dir) wasi-sdk-path
	rm -rf $(wasi_posix_out)
	mkdir -p $(wasi_posix_out)/include/third_party
	cp -r wasi_posix/include $(wasi_posix_out)/
	install -m 755 wasi_posix/wasi-posix-cc $(wasi_posix_out)/
	cp wasi_ext_lib.h $(wasi_posix_out)/include/
	cp -r $(third_party_dir)/termios $(third_party_dir)/json $(wasi_posix_out)/include/third_party/
	$(call wasi_posix_variant,,,wasm32-wasip1,wasi_posix)
	$(call wasi_posix_variant,-fork,$(wasi_posix_fork_config),wasm32-wasip1,wasi_posix fork)
	$(call wasi_posix_variant,-threads,$(wasi_posix_threads_config),wasm32-wasip1-threads,wasi_posix)
	$(call wasi_posix_variant,-threads-fork,$(wasi_posix_threads_config) $(wasi_posix_fork_config),wasm32-wasip1-threads,wasi_posix fork)

.PHONY: wasi_posix

clean: $(bin_dir)
	rm -rf $(bin_dir)

$(bin_dir):
	mkdir $(bin_dir)

wasi-sdk-path:
ifndef WASI_SDK_PATH
	$(error WASI_SDK_PATH is undefined)
endif
