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

wasi_posix: wasi_ext_lib
	rm -rf $(wasi_posix_out)
	mkdir -p $(wasi_posix_out)/lib
	cp -r wasi_posix/include wasi_posix/wasi_posix.cfg $(wasi_posix_out)/
	mkdir -p $(wasi_posix_out)/include/third_party
	cp wasi_ext_lib.h $(wasi_posix_out)/include/
	cp -r $(third_party_dir)/termios $(third_party_dir)/json $(wasi_posix_out)/include/third_party/
	$(cc) --target=wasm32-wasip1 --config=$(wasi_posix_out)/wasi_posix.cfg $(CFLAGS) \
		-fno-sanitize-coverage=func,trace-pc -Wno-macro-redefined -Wno-unused-result -Os \
		-c wasi_posix/wasi_posix.c -o $(bin_dir)/wasi_posix.o
	$(ar) rcs $(wasi_posix_out)/lib/libwasi_posix.a $(bin_dir)/wasi_posix.o
	$(cc) $(CFLAGS) $(json_prefix) -I $(third_party_dir) -O -c wasi_ext_lib.c -o $(wasi_posix_out)/lib/wasi_ext_lib.o
	$(cc) $(CFLAGS) $(json_prefix) -O -c $(third_party_dir)/json/json.c -o $(wasi_posix_out)/lib/json.o
	$(ar) rcs $(wasi_posix_out)/lib/libwasi_ext_lib.a $(wasi_posix_out)/lib/wasi_ext_lib.o \
		$(wasi_posix_out)/lib/json.o $(bin_dir)/termios.o
	rm $(wasi_posix_out)/lib/wasi_ext_lib.o $(wasi_posix_out)/lib/json.o

.PHONY: wasi_posix

clean: $(bin_dir)
	rm -rf $(bin_dir)

$(bin_dir):
	mkdir $(bin_dir)

wasi-sdk-path:
ifndef WASI_SDK_PATH
	$(error WASI_SDK_PATH is undefined)
endif
