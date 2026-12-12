CC = clang
CFLAGS = -O2 -Wall -Wextra -fobjc-arc -I/opt/homebrew/include
LDFLAGS = -framework Foundation -framework IOBluetooth -framework CoreBluetooth \
          -framework AudioToolbox -framework CoreAudio -framework IOKit \
          -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib \
          -lavcodec -lavutil -lswresample -lpthread

all: bt_a2dp_sink bt_udp_rx mini_speakers_bar left_speaker_bar

bt_a2dp_sink: bt_a2dp_sink.m direct_audio.h web_ui.h
	$(CC) $(CFLAGS) -o $@ bt_a2dp_sink.m $(LDFLAGS)

bt_udp_rx: bt_udp_rx.c direct_audio.h rx_web_ui.h
	$(CC) -O2 -Wall -Wextra -o $@ bt_udp_rx.c -framework AudioToolbox -framework CoreAudio -framework CoreFoundation -framework IOKit -lm

mini_speakers_bar: mini_speakers_bar.m
	$(CC) -O2 -Wall -Wextra -fobjc-arc -o $@ mini_speakers_bar.m -framework Cocoa

left_speaker_bar: left_speaker_bar.m
	$(CC) -O2 -Wall -Wextra -fobjc-arc -o $@ left_speaker_bar.m -framework Cocoa

clean:
	rm -f bt_a2dp_sink bt_udp_rx mini_speakers_bar left_speaker_bar
