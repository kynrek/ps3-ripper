# PS3 Ripper Makefile
#   make          ps3_ripper.elf   (normal app)
#   make self     ps3_ripper.self  (+ .fake.self)
#   make probe    ps3_probe.self   (read-only hardware probe, exits to XMB when done)
#   make app-pkg  ps3_ripper.pkg   (full ripper app, installable from the XMB)
#   make test     host-side tests (Linux gcc, -DOSAL_POSIX)

# Toolchain and SDK paths (overridable from the environment / command line)
PS3DEV  ?= /home/kynrek/ps3dev
PSL1GHT ?= $(PS3DEV)/psl1ght
export PS3DEV PSL1GHT

# ppu_rules prepends $(PS3DEV)/bin and $(PS3DEV)/ppu/bin to PATH and
# defines CC (ppu-gcc), MACHDEP, LIBPSL1GHT_INC/LIB and the %.self/%.pkg rules.
include $(PSL1GHT)/ppu_rules

# Project paths
INC     = -Iinclude
SRC_DIR = src
OBJ_DIR = build

# Source and Objects
SRCS = $(wildcard $(SRC_DIR)/*.c)
OBJS = $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRCS))
DEPS = $(OBJS:.o=.d)

# Target
TARGET = ps3_ripper.elf
# Not named "SELF": ppu_rules already uses that name for the make_self tool.
SELF_FILE = $(TARGET:.elf=.self)

# Compiler and Flags (EXTRA_CFLAGS is used by the probe build)
CFLAGS  = $(INC) $(LIBPSL1GHT_INC) -O2 -Wall -Wextra -mcpu=cell $(MACHDEP) -MMD -MP $(EXTRA_CFLAGS)
# No --gc-sections: the known-good PSL1GHT samples don't use it (removed while
# chasing the first-run hang, to rule it out).
LDFLAGS = $(MACHDEP) $(LIBPSL1GHT_LIB)
LIBS    = -lrsx -lgcm_sys -lsysutil -lnet -lsysfs -lsysmodule -lrt -llv2 -lm

# Default Rule
all: $(TARGET)

self: $(SELF_FILE)

# Same sources, separate object dir, PROBE_ONLY main().
probe:
	$(MAKE) OBJ_DIR=build_probe TARGET=ps3_probe.elf EXTRA_CFLAGS=-DPROBE_ONLY all self

# Installable package (EBOOT.BIN signed the same way as the ps3load.pkg that
# launches fine on the console; PS3LOAD's exitspawn of a .self does not).
PROBE_PKG_VARS = OBJ_DIR=build_probe TARGET=ps3_probe.elf EXTRA_CFLAGS=-DPROBE_ONLY \
                 BUILDDIR=$(CURDIR)/build_probe TITLE="PS3 Ripper Probe" APPID=PS3RPROBE \
                 CONTENTID=UP0001-PS3RPROBE_00-0000000000000000
probe-pkg:
	$(MAKE) $(PROBE_PKG_VARS) all self ps3_probe.pkg

# Installable package of the full ripper app (same signing as probe-pkg).
APP_PKG_VARS = OBJ_DIR=build_app TARGET=ps3_ripper.elf \
               BUILDDIR=$(CURDIR)/build_app TITLE="PS3 Ripper" APPID=PS3RIPPER \
               CONTENTID=UP0001-PS3RIPPER_00-0000000000000000
app-pkg:
	$(MAKE) $(APP_PKG_VARS) all self ps3_ripper.pkg

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJ_DIR):
	mkdir -p $(OBJ_DIR)

# ---------------------------------------------------------------- host tests
HOSTCC     ?= gcc
HOSTCFLAGS  = -O2 -Wall -Wextra -DOSAL_POSIX -Iinclude
HOST_SRCS   = src/pipeline.c src/local_store.c src/logger.c
E2E_SRCS    = $(HOST_SRCS) src/ripper.c src/disc_reader.c src/decryptor.c src/probe.c src/sha256.c \
              src/privilege_escalation.c \
              tests/stub_streamer.c

test:
	mkdir -p build
	$(HOSTCC) $(HOSTCFLAGS) $(HOST_SRCS) tests/pipeline_host_test.c -lpthread -o build/pipeline_host_test
	$(HOSTCC) $(HOSTCFLAGS) src/logger.c tests/logger_host_test.c -lpthread -o build/logger_host_test
	$(HOSTCC) $(HOSTCFLAGS) $(E2E_SRCS) tests/rip_e2e_host_test.c -lpthread -o build/rip_e2e_host_test
	./build/pipeline_host_test
	./build/logger_host_test
	./build/rip_e2e_host_test

clean:
	rm -rf build build_probe build_app ps3_ripper.elf ps3_ripper.self ps3_ripper.fake.self \
	       ps3_probe.elf ps3_probe.self ps3_probe.fake.self ps3_probe.pkg ps3_probe.gnpdrm.pkg \
	       ps3_ripper.pkg ps3_ripper.gnpdrm.pkg

-include $(DEPS)

.PHONY: all self probe probe-pkg app-pkg clean test
