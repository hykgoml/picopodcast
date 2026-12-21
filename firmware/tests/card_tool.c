// Uses the player's card code on an image file. tests/test_card.py runs it.
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "card.h"
#include "decoder.h"
#include "fake_card.h"
#include "sd.h"

static void show(card_state_t state) {
    static const char *const names[] = {"none", "unreadable", "empty", "damaged", "version", "ready"};
    printf("state %s\nshows %d\nepisodes %d\ncut %d\ncurrent %016" PRIx64 "\ncleared %" PRIu32 "\nvolume %d\n",
           names[state], card.show_count, card.episode_count, card.cut_short, card.current, card.cleared, card.volume);
    printf("requests %" PRIu32 " %" PRIu32 " %" PRIu32 "\n", card.requests[0], card.requests[1], card.requests[2]);
    const int *sets[] = {card.from_mac, card.seen, card.own};
    for (int s = 0; s < 3; s++) {
        printf("%s", s == 0 ? "mac" : s == 1 ? "seen" : "own");
        for (int i = 0; i < CARD_SETTINGS; i++) printf(" %d", sets[s][i]);
        printf("\n");
    }
    for (int s = 0; s < card.show_count; s++) {
        printf("show %s\n", card.text + card.shows[s].title);
        for (int i = card.shows[s].first; i < card.shows[s].first + card.shows[s].count; i++) {
            const card_episode_t *e = &card.episodes[i];
            printf("episode %016" PRIx64 " %d-%d-%d %" PRIu32 " %" PRIu32 " %d %s\n", e->id, e->year, e->month, e->day,
                   e->length_s, e->position_s, e->finished, card.text + e->title);
        }
    }
}

int main(int count, char **words) {
    fake_open(words[1]);
    card_state_t state = CARD_NONE;
    for (int i = 2; i < count; i++) {
        const char *word = words[i];
#define NUMBER() (i + 1 < count ? atoi(words[++i]) : 0)
        if (!strcmp(word, "old")) fake.old = true;
        else if (!strcmp(word, "mistakes")) fake.mistakes = NUMBER();
        else if (!strcmp(word, "cut")) fake.cut_after = NUMBER();
        else if (!strcmp(word, "pull")) fake.present = false;
        else if (!strcmp(word, "insert")) { fake.present = true; fake.cut_after = -1; fake_power(); }
        else if (!strcmp(word, "swap")) { fake_open(words[++i]); }
        else if (!strcmp(word, "here")) printf("here %d\n", card_here());
        else if (!strcmp(word, "load")) state = card_load();
        else if (!strcmp(word, "show")) show(state);
        else if (!strcmp(word, "at")) { // episode, seconds, finished
            card_episode_t *e = &card.episodes[NUMBER()];
            e->position_s = (uint32_t)NUMBER();
            e->finished = NUMBER();
            card.current = e->id;
        }
        else if (!strcmp(word, "save")) printf("saved %d\n", card_save_progress());
        else if (!strcmp(word, "player")) {
            static char text[2048];
            card_headphones_t headphones[] = {{"Ear\"Fun\\ \xC3\xA9", true}, {"Cut \xC3", false}};
            uint32_t handled[] = {1, 2, 3};
            int settings[] = {10, 45, 60, 50, 0, 0, 15, 2};
            assert(card_player_json(text, sizeof text, headphones, 2, handled, settings, 65));
            assert(!card_player_json(text, 100, headphones, 2, handled, settings, 65));
            assert(card_player_json(text, sizeof text, headphones, 2, handled, settings, 65));
            printf("player %d\n", card_save_player(text));
        }
        else if (!strcmp(word, "copy")) { // an episode, to a file, in odd-sized pieces
            uint32_t size = card_open(NUMBER());
            FILE *out = fopen(words[++i], "wb");
            static uint8_t piece[3000];
            for (uint32_t at = 0, got; at < size && (got = (uint32_t)card_read(NULL, at, piece, 1 + at % 2999)); at += got)
                fwrite(piece, 1, got, out);
            fclose(out);
            printf("size %" PRIu32 "\n", size);
        }
        else if (!strcmp(word, "decode")) {
            static decoder_t d;
            static int16_t pcm[DECODER_MAX_SAMPLES];
            uint32_t size = card_open(NUMBER()), samples = 0;
            assert(decoder_open(&d, card_read, NULL, size));
            uint32_t length = decoder_duration_ms(&d);
            decoder_seek(&d, length / 2);
            fake.reads = 0;
            for (int n; (n = decoder_next(&d, pcm));) samples += (uint32_t)n;
            printf("length %" PRIu32 " second-half %" PRIu32 "\n", length, samples / 44);
        }
        else if (!strcmp(word, "writes")) printf("writes %" PRIu32 "\n", fake.writes);
        else { printf("? %s\n", word); return 1; }
    }
    return 0;
}
