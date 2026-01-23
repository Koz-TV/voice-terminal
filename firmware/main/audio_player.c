#include "audio_player.h"

// TODO: Implement I2S init + ringbuffer playback task.
// For MVP, audio_player_play_stream should read from net_client_read()
// and feed i2s_write in real time.

void audio_player_init(void) {}

void audio_player_play_stream(net_client_stream_t* stream) {
    (void)stream;
}
