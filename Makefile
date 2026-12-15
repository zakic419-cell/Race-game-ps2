EE_BIN = nfs_ps2_3d_v4.elf
EE_OBJS = main.o

CXX = mips64r5900el-ps2-elf-g++
LD  = mips64r5900el-ps2-elf-g++

INCS = -I$(PS2SDK)/ee/include \
       -I$(PS2SDK)/common/include \
       -I$(PS2SDK)/ports/include \
       -I$(PS2DEV)/gsKit/include \
       -I$(PS2DEV)/gsKit/ee/gs/include \
       -I$(PS2DEV)/gsKit/ee/dma/include

CXXFLAGS = -D_EE -G0 -O2 -Wall -gdwarf-2 -gz -fno-exceptions -fno-rtti $(INCS)

LDFLAGS = -T$(PS2SDK)/ee/startup/linkfile \
          -L$(PS2SDK)/ee/lib \
          -L$(PS2DEV)/gsKit/lib \
          -L$(PS2DEV)/gsKit/ee/gs/lib \
          -L$(PS2DEV)/gsKit/ee/dma/lib \
          -L$(PS2SDK)/ports/lib

LIBS = -lgskit -ldmakit -lpad -lpatches -lm -lstdc++ -lc -lkernel

all: $(EE_BIN)
	@ls -lh $(EE_BIN)

$(EE_OBJS): main.cpp
	$(CXX) $(CXXFLAGS) -c main.cpp -o $(EE_OBJS)

$(EE_BIN): $(EE_OBJS)
	$(LD) $(LDFLAGS) -o $(EE_BIN) $(EE_OBJS) $(LIBS)

clean:
	rm -f $(EE_BIN) $(EE_OBJS)
