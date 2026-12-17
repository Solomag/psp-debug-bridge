TARGET = pspdb_setup
OBJS = main.o pluginsedit.o

CFLAGS = -O2 -G0 -Wall
ASFLAGS = $(CFLAGS)
LIBS = -lpspdisplay -lpspctrl

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = PSP Debug Bridge setup
PSP_EBOOT_ICON = ../../plugin/ICON0.PNG
PSP_FW_VERSION = 660

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
