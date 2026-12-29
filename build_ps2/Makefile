EE_BIN = SPIRAL.ELF
EE_OBJS = main_ps2.o
EE_LIBS = -lgskit -ldmakit -lpatches -lpad -lm

all: $(EE_BIN)

%.o: %.cpp
	ee-g++ -O2 -G0 -Wall -I$(PS2SDK)/ports/include -I$(GSKIT)/include -c $< -o $@

$(EE_BIN): $(EE_OBJS)
	ee-g++ -mno-crt0 -T$(PS2SDK)/ee/startup/linkfile -o $@ $(EE_OBJS) \
		-L$(PS2SDK)/ee/lib -L$(GSKIT)/lib $(EE_LIBS) -lc -lkernel

clean:
	rm -f $(EE_BIN) $(EE_OBJS)