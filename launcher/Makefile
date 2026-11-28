LIBPS4  ?= /home/claude/oo/psdk/libPS4
COMMON  := -Os -ffunction-sections -fdata-sections -fno-builtin -nostartfiles -nostdlib -m64 -mabi=sysv -mcmodel=small -fpie -ffreestanding -fcf-protection=none -fno-stack-protector -march=btver2 -mtune=btver2
CFLAGS  := -I$(LIBPS4)/include -std=c11 -masm=intel -Wall -Wextra $(COMMON)
JBCFLAGS:= -std=gnu11 -mno-red-zone $(COMMON)
LFLAGS  := -Xlinker -T $(LIBPS4)/linker.x -Wl,--build-id=none -Wl,--gc-sections
JBCOBJ  := build/jailbreak.o build/kernelrw.o build/utils.o

pkgq_launcher.bin: pkgq_launcher.elf
	objcopy -O binary $< $@
	truncate -s %16384 $@

build/%.o: jbc/%.c
	@mkdir -p build
	gcc -c $(JBCFLAGS) -o $@ $<

pkgq_launcher.elf: source/main.c $(JBCOBJ)
	gcc $(LIBPS4)/crt0.s source/main.c $(JBCOBJ) -o $@ $(CFLAGS) $(LFLAGS) -L$(LIBPS4) -lPS4

clean:
	rm -rf build pkgq_launcher.elf pkgq_launcher.bin
