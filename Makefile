TITLE       := PKG Queue
VERSION     := 1.00
TITLE_ID    := ANTI00001
CONTENT_ID  := IV0000-ANTI00001_00-PKGQUEUE00000000

TOOLCHAIN   ?= $(OO_PS4_TOOLCHAIN)
BIN         := $(TOOLCHAIN)/bin/linux
INTDIR      := build
LIBS        := -lc -lkernel -lSceVideoOut -lScePad -lSceUserService -lSceSysmodule -lSceSystemService -lSceBgft

CFLAGS      := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wno-unused-function -c -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include
JBCFLAGS    := --target=x86_64-pc-freebsd12-elf -fPIC -O2 -ffreestanding -fno-builtin -mno-red-zone -c
LDFLAGS     := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

OBJS := $(INTDIR)/main.o $(INTDIR)/jbc_jailbreak.o $(INTDIR)/jbc_kernelrw.o $(INTDIR)/jbc_utils.o
LIBMODULES := sce_module/libc.prx sce_module/libSceFios2.prx

all: $(CONTENT_ID).pkg

$(INTDIR):
	mkdir -p $@

$(INTDIR)/main.o: src/main.c src/font8x8_basic.h | $(INTDIR)
	clang $(CFLAGS) -o $@ $<

$(INTDIR)/jbc_%.o: jbc/%.c | $(INTDIR)
	clang $(JBCFLAGS) -o $@ $<

eboot.bin: $(OBJS)
	ld.lld $(OBJS) -o $(INTDIR)/pkgq.elf $(LDFLAGS)
	$(BIN)/create-fself -in=$(INTDIR)/pkgq.elf -out=$(INTDIR)/pkgq.oelf --eboot "eboot.bin" --paid 0x3800000000000011

sce_sys/param.sfo: Makefile
	$(BIN)/PkgTool.Core sfo_new $@
	$(BIN)/PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(BIN)/PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	$(BIN)/PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	$(BIN)/PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	$(BIN)/PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(BIN)/PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(BIN)/PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(BIN)/PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	$(BIN)/PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(BIN)/PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

pkg.gp4: eboot.bin sce_sys/about/right.sprx sce_sys/param.sfo sce_sys/icon0.png $(LIBMODULES)
	$(BIN)/create-gp4 -out $@ --content-id=$(CONTENT_ID) --files "$^"

$(CONTENT_ID).pkg: pkg.gp4
	$(BIN)/PkgTool.Core pkg_build $< .

clean:
	rm -rf $(INTDIR) eboot.bin pkg.gp4 sce_sys/param.sfo *.pkg
