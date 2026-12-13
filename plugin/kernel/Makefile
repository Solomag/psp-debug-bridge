TARGET = remotectrl
OBJS = main.o

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

USE_KERNEL_LIBC = 1
USE_KERNEL_LIBS = 1

INCDIR = ../common
CFLAGS = -O2 -G0 -Wall -fno-builtin
ASFLAGS = $(CFLAGS)
LDFLAGS = -nostartfiles

# kernel NIDs changed in 6.60: use the 6.60 stubs where the SDK has them
LIBS = -lpspsystemctrl_kernel -lpspmodulemgr_kernel_660 -lpsploadcore_kernel_660 \
       -lpspthreadman_kernel_660 -lpspsysmem_kernel_660 -lpspinit_kernel_660 \
       -lpspdisplay_driver -lpsppower_driver -lz -lgcc

PSP_FW_VERSION = 660

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
