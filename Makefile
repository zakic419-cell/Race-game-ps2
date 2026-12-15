# Makefile for Need for Speed: Underground PS2 Edition v4.0 (C++ / PS2SDK / gsKit)
EE_BIN = nfs_ps2_3d_v4.elf
EE_OBJS = main.o

EE_INCS += -I$(PS2SDK)/ee/include -I$(PS2SDK)/common/include -I$(PS2SDK)/ports/include
EE_LDFLAGS += -L$(PS2SDK)/ee/lib -L$(PS2SDK)/ports/lib
EE_LIBS = -L$(PS2DEV)/gsKit/lib -lgskit -lpad -lpatches -lm -lstdc++


EE_CXXFLAGS += -O2 -Wall -fno-exceptions -fno-rtti

all: $(EE_BIN)

clean:
	rm -f $(EE_BIN) $(EE_OBJS)

run: $(EE_BIN)
	ps2client execee host:$(EE_BIN)

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal_cpp
