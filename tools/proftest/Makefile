TARGET = proftest
OBJS = main.o

CFLAGS = -O2 -G0 -Wall -g
LIBS = -lpspdisplay

BUILD_PRX = 1
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = pspdb ProfTest

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
