#pragma once
#include "net_client.h"

void audio_player_init(void);
void audio_player_play_stream(net_client_stream_t* stream);
void audio_player_set_active(bool active);
void audio_player_refresh_codec(void);
void audio_player_deinit(void);
