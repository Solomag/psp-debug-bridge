TARGET = rctest
OBJS = main.o

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

CFLAGS = -O2 -G0 -Wall -fno-builtin
ASFLAGS = $(CFLAGS)
LDFLAGS = -nostartfiles -nostdlib
LIBS = -lpspmodinfo -lpspuser -lgcc

PSP_FW_VERSION = 660

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
