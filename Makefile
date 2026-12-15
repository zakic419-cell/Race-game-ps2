EE_BIN = nfs_ps2_3d_v4.elf
EE_OBJS = main.o

EE_INCS += -I$(PS2SDK)/ports/include -I$(PS2DEV)/gsKit/include -I$(PS2DEV)/gsKit/ee/gs/include -I$(PS2DEV)/gsKit/ee/dma/include
EE_CXXFLAGS += -D_EE -G0 -O2 -Wall -gdwarf-2 -gz -fno-exceptions -fno-rtti

EE_LDFLAGS += -L$(PS2DEV)/gsKit/lib -L$(PS2DEV)/gsKit/ee/gs/lib -L$(PS2DEV)/gsKit/ee/dma/lib -L$(PS2SDK)/ports/lib
EE_LIBS += -lgskit -ldmakit -lpad -lpatches -lm -lstdc++

all: $(EE_BIN)
	@ls -lh $(EE_BIN) || ls -lh *.elf || true
	@pwd && ls -la

clean:
	rm -f $(EE_BIN) $(EE_OBJS)

include $(PS2SDK)/samples/Makefile.eeglobal_cpp
