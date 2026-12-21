#include "light.h"

#define CONNECTED_MS 2000
#define LOOK_GAP_MS 3500 // tries to connect have gaps between them; blink through those
#define LOOK_EVERY_MS 2000
#define LOOK_ON_MS 500
#define PLAY_EVERY_MS 4000
#define PLAY_ON_MS 60

typedef enum { NOTHING, JUST_CONNECTED, CARD, LOOKING, PLAYING } reason_t;

light_t light_now(light_facts_t facts, uint32_t now) {
    static bool was_connected, greeting, looking;
    static uint32_t connected_at, looked_at, since;
    static reason_t reason;

    if (facts.connected && !was_connected) greeting = true, connected_at = now;
    was_connected = facts.connected;
    if (!facts.connected || now - connected_at >= CONNECTED_MS) greeting = false;
    if (facts.looking) looking = true, looked_at = now;
    if (facts.connected || now - looked_at >= LOOK_GAP_MS) looking = false;

    reason_t next = greeting ? JUST_CONNECTED : facts.card_trouble ? CARD : looking ? LOOKING
                    : facts.playing && !facts.screen_on ? PLAYING : NOTHING;
    if (next != reason) reason = next, since = now; // blinks start lit
    switch (reason) {
    case JUST_CONNECTED: return LIGHT_BLUE;
    case CARD: return LIGHT_ORANGE;
    case LOOKING: return (now - since) % LOOK_EVERY_MS < LOOK_ON_MS ? LIGHT_BLUE : LIGHT_OFF;
    case PLAYING: return (now - since) % PLAY_EVERY_MS < PLAY_ON_MS ? LIGHT_GREEN : LIGHT_OFF;
    default: return LIGHT_OFF;
    }
}
