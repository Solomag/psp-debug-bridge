.DEFAULT_GOAL := all
TARGET = pspdb_setup
OBJS = main.o pluginsedit.o payload.o

PAYLOAD_DEPS = ../../plugin/kernel/pspdb.prx ../../plugin/net/pspdb_net.prx ../../plugin/pspdb.ini

payload.c: $(PAYLOAD_DEPS) mkpayload.sh
	./mkpayload.sh $@ prx=../../plugin/kernel/pspdb.prx net=../../plugin/net/pspdb_net.prx ini=../../plugin/pspdb.ini

CFLAGS = -O2 -G0 -Wall
ASFLAGS = $(CFLAGS)
LIBS = -lpspdisplay -lpspctrl

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = PSP Debug Bridge setup
PSP_EBOOT_ICON = ../../plugin/ICON0.PNG
PSP_FW_VERSION = 660

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

EXTRA_CLEAN = payload.c
