include $(PSL1GHT)/ppu_rules

CFLAGS += $(LIBPSL1GHT_INC)
LDFLAGS += $(LIBPSL1GHT_LIB)

all: hello.elf disc_check.elf

hello.elf: hello.o
	$(CC) $(LDFLAGS) hello.o -o hello.elf

disc_check.elf: disc_check.o
	$(CC) $(LDFLAGS) disc_check.o -o disc_check.elf

clean:
	rm -f *.o *.elf
