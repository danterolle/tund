THIRD_PARTY_SRC := third_party/monocypher/monocypher.c
PROTO_SRC := src/protocol/protocol.c src/protocol/peer_list.c $(THIRD_PARTY_SRC)
APP_SRC  := src/app/main.c src/app/cli.c src/app/events.c src/app/log.c src/app/platform.c
WIN_RUNTIME_SRC := src/app/win_runtime.c
UI_SRC   := src/ui/tui.c src/ui/render.c src/ui/events.c
CLIENT_SRC := src/core/client/client.c src/core/client/tunnel.c src/core/client/reconnect.c src/core/client/peers.c src/core/client/peer_list.c src/core/client/register.c src/core/client/handlers.c src/core/client/session.c src/core/client/log.c
AUTO_SRC := src/core/auto/auto.c src/core/auto/tailscale.c
SERVER_SRC := src/core/server/server.c src/core/server/peers.c src/core/server/peer_list.c src/core/server/handlers.c src/core/server/data.c src/core/server/keepalive.c src/core/server/threads.c src/core/server/log.c

ifneq ($(filter MINGW%,$(UNAME_S)),)
    APP_SRC += $(WIN_RUNTIME_SRC)
endif

SRCS := $(APP_SRC) src/net/network.c $(AUTO_SRC) $(SERVER_SRC) $(CLIENT_SRC) $(UI_SRC) $(PROTO_SRC) $(TUN_SRC)
HDRS := src/app/tund.h src/app/version.h src/app/cli.h src/app/events.h src/app/log.h src/app/platform.h src/app/win_runtime.h src/protocol/protocol.h third_party/monocypher/monocypher.h src/tun/tun.h src/tun/windows/internal.h src/net/network.h src/core/auto/auto.h src/core/server/server.h src/core/server/internal.h src/core/client/client.h src/core/client/internal.h src/ui/tui.h src/ui/tui_internal.h
