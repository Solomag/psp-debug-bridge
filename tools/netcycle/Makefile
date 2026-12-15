TARGET = netcycle
OBJS = main.o

CFLAGS = -O2 -G0 -Wall
ASFLAGS = $(CFLAGS)
LIBS = -lpspnet -lpspnet_inet -lpspnet_apctl -lpsputility

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = RC NetCycle test
PSP_FW_VERSION = 660

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
