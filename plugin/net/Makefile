TARGET = remotectrl_net
OBJS = main.o mini.o RemoteCtrlLib.o

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

INCDIR = ../common
CFLAGS = -O2 -G0 -Wall -fno-builtin -fno-tree-loop-distribute-patterns
ASFLAGS = $(CFLAGS)

# no newlib: mini.c has what main.c and zlib use
LDFLAGS = -nostartfiles -nostdlib
LIBS = -lpspnet -lpspnet_inet -lpspnet_apctl -lpsputility -lpspwlan -lpspmodinfo -lpspuser -lgcc

PSP_FW_VERSION = 660

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
