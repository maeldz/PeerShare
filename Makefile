# PeerShare — LAN file and folder transfer between PS5 consoles (PS5 payload ELF).
#
# Build:
#   export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk LLVM_CONFIG=/path/to/llvm-config
#   make            -> build/PeerShare.elf
#
# prospero-clang++ from the PS5 payload SDK, -std=c++20.

ifndef PS5_PAYLOAD_SDK
$(error PS5_PAYLOAD_SDK is undefined — point it at the ps5-payload-sdk checkout)
endif

include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

SRC_DIR   := source/backend/src
INC_DIR   := source/backend/include
BUILD_DIR := build
ELF       := $(BUILD_DIR)/PeerShare.elf

SRC_CPP := $(wildcard $(SRC_DIR)/*.cpp)
OBJ_CPP := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/obj/%.o,$(SRC_CPP))
OBJ_C   := $(BUILD_DIR)/obj/ps5_http_bridge.o
MONO_DIR := source/third_party/monocypher
OBJ_MONO := $(BUILD_DIR)/obj/monocypher.o $(BUILD_DIR)/obj/monocypher-ed25519.o
OBJ     := $(OBJ_CPP) $(OBJ_C) $(OBJ_MONO)

# Internet rendezvous baked into the build, so consoles on other networks find each other without
# anyone typing an address. make TRACKER_URL= builds a PeerShare without a tracker.
TRACKER_URL ?= http://peershare.belias.com.br
# The catalog: catalog/titles.json in the repository, signed by the "catalog" GitHub Actions workflow
# whenever it changes on main. CATALOG_KEY is that workflow's public key (its private key is the
# repository secret CATALOG_SIGNING_KEY); consoles accept only lists it signed. CATALOG_URL is the catalog
# folder: the signed list is <url>signed/<key>.json, piece lists <url>pieces/<content>.json. Without CATALOG_KEY nothing is shared.
# Changing either needs a rebuild of peer_transfer.o (make clean).
CATALOG_KEY ?= efca90498810f64f525652984c7a1421075bc1d6c90c9de65c6a422113e34102
CATALOG_URL ?= https://raw.githubusercontent.com/maeldz/PeerShare/main/catalog/

CXXFLAGS_PS5 := -std=c++20 -O2 -Wall -Wframe-larger-than=16384 -I$(INC_DIR) \
                -I$(PS5_PAYLOAD_SDK)/target/include \
                -I$(PS5_PAYLOAD_SDK)/target/user/homebrew/include \
                -DPROSPEROMGR_PS5 $(if $(TRACKER_URL),-DPEER_TRACKER_URL='"$(TRACKER_URL)"') \
                $(if $(CATALOG_KEY),-DPEER_CATALOG_KEY='"$(CATALOG_KEY)"') \
                $(if $(CATALOG_URL),-DPEER_CATALOG_URL='"$(CATALOG_URL)"')
CFLAGS_PS5 := -std=c11 -O2 -Wall -I$(INC_DIR) -DPROSPEROMGR_PS5 \
              -I$(PS5_PAYLOAD_SDK)/target/include \
              -I$(PS5_PAYLOAD_SDK)/target/user/homebrew/include

LDFLAGS_PS5 := $(PS5_PAYLOAD_SDK)/target/lib/libmbedcrypto.a $(PS5_PAYLOAD_SDK)/target/lib/libmicrohttpd.a \
               -L$(PS5_PAYLOAD_SDK)/target/lib -lpthread -lkernel_sys \
               -lSceNotification -lSceNetCtl -lSceHttp -lSceHttp2 -lSceSsl -lSceNet -lz

.PHONY: all clean

all: $(ELF)

$(ELF): $(OBJ)
	@mkdir -p $(dir $@)
	$(CXX) -o $@ $(OBJ) $(LDFLAGS_PS5)

$(BUILD_DIR)/obj/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_PS5) -MMD -MP -c -o $@ $<

$(OBJ_C): $(SRC_DIR)/ps5_http_bridge.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_PS5) -MMD -MP -c -o $@ $<

$(BUILD_DIR)/obj/%.o: $(MONO_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_PS5) -MMD -MP -c -o $@ $<

-include $(OBJ:.o=.d)

clean:
	rm -rf $(BUILD_DIR)
