#include "headphones.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "btstack.h"
#include "btstack_tlv.h"
#include "known.h"
#include "pico/time.h"

#define RATE 44100
#define TICK_MS 100
#define VOLUME_SETTLE_MS 1000
#define SEND_MS 10
#define SEARCH_UNITS 8 // of 1.28 s
#define CONNECT_TIMEOUT_MS 20000
#define PAIR_TIMEOUT_MS 40000
#define RETRY_ROUNDS 5
#define RETRY_WAIT_MS 3000
#define FOUND_MAX 12
#define KNOWN_TAG 0x504F4448 // "PODH"

static const headphones_callbacks_t *callbacks;
static btstack_packet_callback_registration_t hci_registration;
static btstack_timer_source_t tick_timer, send_timer;
static bool radio_on;

static known_t known;
static bool rejected; // rejected_addr no longer accepts our key
static bd_addr_t rejected_addr;

static struct {
    bd_addr_t addr;
    char name[KNOWN_NAME];
    uint8_t repetition;
    uint16_t clock;
    int8_t rssi;
    bool asked; // for its name
} found[FOUND_MAX];
static int found_count;

static enum { IDLE, SEARCHING, NAMING, CONNECTING, CONNECTED, LEAVING } state;
static uint32_t state_since;

// The headphones being connected to, or connected
static bd_addr_t peer;
static bool pairing;       // the user asked to pair with peer
static bool announced;     // callbacks->connected(true) was called
static uint8_t last_reason;

// What to do once the current connection has gone
static enum { THEN_NOTHING, THEN_FIND, THEN_PAIR, THEN_CONNECT } then;
static bd_addr_t then_addr;

static bool retrying;
static uint32_t retry_round, retry_index, retry_at;

// Stream
static uint16_t a2dp_cid, avrcp_cid;
static uint8_t seid;
static bool stream_open, streaming, want_sound, changing;
static uint32_t changing_since, quiet_since;
static uint8_t sbc_capabilities[] = {(AVDTP_SBC_44100 << 4) | AVDTP_SBC_STEREO | AVDTP_SBC_JOINT_STEREO, 0xFF, 2, 53};
static uint8_t sbc_configuration[4];
static const btstack_sbc_encoder_t *encoder;
static btstack_sbc_encoder_bluedroid_t encoder_state;
static uint8_t packet_data[1030];
static uint16_t packet_used, packet_max;
static bool packet_waiting;
static uint32_t rtp_time;
static uint64_t started_us, produced;
static uint32_t delays, headset_volume = 255;
static int wanted_volume; // percent
static bool volume_waiting, volume_works;
static uint32_t volume_sent_at;

static uint32_t now_ms(void) { return btstack_run_loop_get_time_ms(); }

static void enter(int next) {
    state = next;
    state_since = now_ms();
}

// Paired devices

static void save_known(void) {
    const btstack_tlv_t *tlv;
    void *context;
    btstack_tlv_get_instance(&tlv, &context);
    if (tlv && tlv->store_tag(context, KNOWN_TAG, (const uint8_t *)&known, sizeof known))
        printf("! Could not save the paired list\n");
}

static bool has_key(const bd_addr_t addr) {
    bd_addr_t copy;
    link_key_t key;
    link_key_type_t type = 0;
    bd_addr_copy(copy, addr);
    return gap_get_link_key_for_bd_addr(copy, key, &type);
}

// The stack stores the keys; this player stores names and order. Make the two agree.
static void load_known(void) {
    const btstack_tlv_t *tlv;
    void *context;
    btstack_tlv_get_instance(&tlv, &context);
    if (!tlv || !known_valid(&known, tlv->get_tag(context, KNOWN_TAG, (uint8_t *)&known, sizeof known)))
        memset(&known, 0, sizeof known);
    for (int i = (int)known.count - 1; i >= 0; i--)
        if (!has_key(known.devices[i].addr)) known_remove(&known, i);
    btstack_link_key_iterator_t it;
    if (!gap_link_key_iterator_init(&it)) return;
    bd_addr_t addr;
    link_key_t key;
    link_key_type_t type;
    while (gap_link_key_iterator_get_next(&it, addr, key, &type))
        if (known_find(&known, addr) < 0) known_append(&known, addr);
    gap_link_key_iterator_done(&it);
}

static void remember_peer(void) {
    const char *name = NULL;
    for (int i = 0; i < found_count; i++)
        if (bd_addr_cmp(found[i].addr, peer) == 0) name = found[i].name;
    bd_addr_t dropped;
    if (known_use(&known, peer, name, dropped)) gap_drop_link_key_for_bd_addr(dropped);
    save_known();
}

static const char *name_of(const bd_addr_t addr) {
    int i = known_find(&known, addr);
    if (i >= 0 && known.devices[i].name[0]) return known.devices[i].name;
    for (i = 0; i < found_count; i++)
        if (bd_addr_cmp(found[i].addr, addr) == 0 && found[i].name[0]) return found[i].name;
    return "Unnamed headphones";
}

// Names come from other devices, so keep only what is safe to print.
static void copy_name(char *to, const uint8_t *from, int len) {
    int used = 0;
    for (int i = 0; i < len && from[i] && used < KNOWN_NAME - 1; i++)
        to[used++] = from[i] >= 32 && from[i] < 127 ? (char)from[i] : '?';
    to[used] = 0;
}

// Connecting

static void stop_sending(void) {
    btstack_run_loop_remove_timer(&send_timer);
    streaming = false;
    packet_waiting = false;
    packet_used = 0;
}

static void start_connecting(const bd_addr_t addr, bool pair) {
    bd_addr_copy(peer, addr);
    pairing = pair;
    gap_set_bondable_mode(pair);
    if (pair) gap_drop_link_key_for_bd_addr(peer); // start afresh
    printf("%s %s...\n", pair ? "Pairing with" : "Connecting to", name_of(peer));
    enter(CONNECTING);
    uint8_t status = a2dp_source_establish_stream(peer, &a2dp_cid);
    if (status) {
        printf("! Could not start connecting (0x%02x)\n", status);
        a2dp_cid = 0;
        gap_set_bondable_mode(0);
        enter(IDLE);
    }
}

static void start_search(void) {
    found_count = 0;
    printf("Searching for about 10 seconds. Put the headphones in pairing mode now.\n");
    enter(SEARCHING);
    if (gap_inquiry_start(SEARCH_UNITS)) {
        printf("! Could not start searching\n");
        enter(IDLE);
    }
}

static void do_next(void) {
    int what = then;
    then = THEN_NOTHING;
    if (what == THEN_FIND) start_search();
    if (what == THEN_PAIR) start_connecting(then_addr, true);
    if (what == THEN_CONNECT) start_connecting(then_addr, false);
}

static void start_retrying(uint32_t wait_ms) {
    retrying = true;
    retry_round = retry_index = 0;
    retry_at = now_ms() + wait_ms;
}

// Close any connection, then carry out "then".
static void leave(void) {
    retrying = false;
    if (state == SEARCHING || state == NAMING) {
        gap_inquiry_stop();
        enter(IDLE);
    }
    if (a2dp_cid) {
        enter(LEAVING);
        if (a2dp_source_disconnect(a2dp_cid) == ERROR_CODE_SUCCESS) return;
        a2dp_cid = 0;
        enter(IDLE);
    }
    if (state == IDLE) do_next();
}

static bool key_refused(uint8_t status) {
    return status == ERROR_CODE_AUTHENTICATION_FAILURE || status == ERROR_CODE_PIN_OR_KEY_MISSING ||
           status == ERROR_CODE_PAIRING_NOT_ALLOWED || status == L2CAP_CONNECTION_PIN_OR_LINK_KEY_MISSING ||
           status == L2CAP_CONNECTION_RESPONSE_RESULT_REFUSED_SECURITY;
}

// The connection has ended or could not be made.
static void gone(uint8_t status) {
    bool was_connected = announced, was_leaving = state == LEAVING;
    stop_sending();
    a2dp_cid = avrcp_cid = 0;
    stream_open = changing = announced = false;
    headset_volume = 255;
    volume_works = false;
    gap_set_bondable_mode(0);
    enter(IDLE);
    if (was_connected) {
        printf("Disconnected from %s\n", name_of(peer));
        callbacks->connected(false, false);
    }
    if (was_leaving) {
        do_next();
    } else if (was_connected) {
        // If the headphones hung up, for example in their case, wait for them to call back.
        if (last_reason == ERROR_CODE_CONNECTION_TIMEOUT) start_retrying(1000);
    } else if (pairing) {
        printf("! Pairing failed (0x%02x). Check that %s is in pairing mode, then: find\n", status, name_of(peer));
    } else if (key_refused(status)) {
        printf("! %s no longer accepts this player. Put it in pairing mode, then: find\n", name_of(peer));
        bd_addr_copy(rejected_addr, peer);
        rejected = true;
        retry_at = now_ms();
    } else {
        printf("Could not reach %s (0x%02x)\n", name_of(peer), status);
        retry_at = now_ms() + 500;
    }
    pairing = false;
}

static void retry(void) {
    if (known.count == 0) {
        retrying = false;
        printf("No headphones are paired. Type: find\n");
        return;
    }
    if (retry_index >= known.count) {
        retry_index = 0;
        retry_at = now_ms() + RETRY_WAIT_MS;
        if (++retry_round >= RETRY_ROUNDS) {
            retrying = false;
            printf("Stopped trying. Turn the headphones on, then type: connect\n");
        }
        return;
    }
    const uint8_t *addr = known.devices[retry_index++].addr;
    if (rejected && bd_addr_cmp(addr, rejected_addr) == 0) return;
    start_connecting(addr, false);
}

static void connection_ready(void) {
    if (announced) return;
    announced = true;
    bool newly = pairing;
    retrying = pairing = false;
    if (rejected && bd_addr_cmp(peer, rejected_addr) == 0) rejected = false;
    gap_set_bondable_mode(0);
    remember_peer();
    enter(CONNECTED);
    printf("Connected to %s\n", name_of(peer));
    callbacks->connected(true, newly);
}

// Sound

static void send_packet(void) {
    uint16_t frame = encoder->sbc_buffer_length(&encoder_state);
    uint8_t count = (uint8_t)(packet_used / frame);
    packet_data[0] = count;
    a2dp_source_stream_send_media_payload_rtp(a2dp_cid, seid, 0, rtp_time, packet_data, packet_used + 1);
    rtp_time += count * encoder->num_audio_frames(&encoder_state);
    packet_used = 0;
    packet_waiting = false;
}

static void send_tick(btstack_timer_source_t *timer) {
    btstack_run_loop_set_timer(timer, SEND_MS);
    btstack_run_loop_add_timer(timer);
    if (packet_waiting) return;
    static int16_t mono[128], stereo[256];
    uint16_t frame = encoder->sbc_buffer_length(&encoder_state);
    int samples = encoder->num_audio_frames(&encoder_state);
    uint64_t due = (time_us_64() - started_us) * RATE / 1000000;
    if (due > produced + RATE / 5) { // the radio was blocked too long to catch up
        delays++;
        produced = due - RATE / 50;
    }
    while (due >= produced + (uint64_t)samples && packet_used + frame + 1 <= packet_max && packet_used / frame < 15) {
        callbacks->audio(mono, samples);
        for (int i = 0; i < samples; i++) stereo[2 * i] = stereo[2 * i + 1] = mono[i];
        encoder->encode_signed_16(&encoder_state, stereo, packet_data + 1 + packet_used);
        packet_used += frame;
        produced += (uint64_t)samples;
    }
    if (packet_used + frame + 1 > packet_max || packet_used / frame >= 15) {
        packet_waiting = true;
        a2dp_source_stream_endpoint_request_can_send_now(a2dp_cid, seid);
    }
}

static void start_sending(void) {
    int max = a2dp_max_media_payload_size(a2dp_cid, seid);
    packet_max = (uint16_t)btstack_min(max, (int)sizeof packet_data);
    packet_used = 0;
    packet_waiting = false;
    started_us = time_us_64();
    produced = 0;
    streaming = true;
    btstack_run_loop_remove_timer(&send_timer);
    btstack_run_loop_set_timer_handler(&send_timer, send_tick);
    btstack_run_loop_set_timer(&send_timer, SEND_MS);
    btstack_run_loop_add_timer(&send_timer);
}

// Start or pause the stream to match want_sound.
static void update_stream(void) {
    if (want_sound) quiet_since = now_ms();
    if (!stream_open || state != CONNECTED) return;
    if (changing && now_ms() - changing_since < 3000) return;
    changing = false;
    uint8_t status = ERROR_CODE_SUCCESS;
    if (want_sound && !streaming) {
        status = a2dp_source_start_stream(a2dp_cid, seid);
    } else if (!want_sound && streaming && now_ms() - quiet_since > 500) {
        status = a2dp_source_pause_stream(a2dp_cid, seid);
    } else {
        return;
    }
    changing = true;
    changing_since = now_ms();
    if (status) printf("! Could not change the stream (0x%02x)\n", status);
}

void headphones_set_volume(int percent) {
    if (percent != wanted_volume) volume_waiting = true;
    wanted_volume = percent;
}

bool headphones_volume_works(void) { return volume_works; }

void headphones_sound(bool on) {
    want_sound = on;
    if (avrcp_cid)
        avrcp_target_set_playback_status(avrcp_cid, on ? AVRCP_PLAYBACK_STATUS_PLAYING : AVRCP_PLAYBACK_STATUS_PAUSED);
    update_stream();
}

// Events

static void show_found(void) {
    enter(IDLE);
    if (found_count == 0) {
        printf("No headphones found. Check that they are in pairing mode, then: find\n");
        return;
    }
    for (int i = 0; i < found_count; i++)
        printf("  %d. %s%s (signal %d)\n", i + 1, found[i].name[0] ? found[i].name : bd_addr_to_str(found[i].addr),
               known_find(&known, found[i].addr) >= 0 ? " [already paired]" : "", found[i].rssi);
    printf("Type: pair 1\n");
}

// Some devices do not send their name with the search result, so ask for it.
static void ask_names(void) {
    for (int i = 0; i < found_count; i++) {
        if (found[i].name[0] || found[i].asked) continue;
        found[i].asked = true;
        if (gap_remote_name_request(found[i].addr, found[i].repetition, found[i].clock | 0x8000) == 0) return;
    }
    show_found();
}

static void add_found(uint8_t *packet) {
    uint32_t class = gap_event_inquiry_result_get_class_of_device(packet);
    if (((class >> 8) & 0x1F) != 4) return; // not an audio device
    bd_addr_t addr;
    gap_event_inquiry_result_get_bd_addr(packet, addr);
    int i = 0;
    while (i < found_count && bd_addr_cmp(found[i].addr, addr)) i++;
    if (i == FOUND_MAX) return;
    if (i == found_count) {
        memset(&found[i], 0, sizeof found[i]);
        bd_addr_copy(found[i].addr, addr);
        found_count++;
    }
    found[i].repetition = gap_event_inquiry_result_get_page_scan_repetition_mode(packet);
    found[i].clock = gap_event_inquiry_result_get_clock_offset(packet);
    if (gap_event_inquiry_result_get_rssi_available(packet))
        found[i].rssi = (int8_t)gap_event_inquiry_result_get_rssi(packet);
    if (gap_event_inquiry_result_get_name_available(packet))
        copy_name(found[i].name, gap_event_inquiry_result_get_name(packet), gap_event_inquiry_result_get_name_len(packet));
}

static void on_hci(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (type != HCI_EVENT_PACKET) return;
    bd_addr_t addr;
    switch (hci_event_packet_get_type(packet)) {
    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING || radio_on) break;
        radio_on = true;
        load_known();
        printf("Bluetooth is ready. Paired headphones: %" PRIu32 "\n", known.count);
        start_retrying(0);
        break;
    case HCI_EVENT_PIN_CODE_REQUEST: // headphones made before 2007
        hci_event_pin_code_request_get_bd_addr(packet, addr);
        if (pairing && bd_addr_cmp(addr, peer) == 0) gap_pin_code_response(addr, "0000");
        else gap_pin_code_negative(addr);
        break;
    case HCI_EVENT_USER_CONFIRMATION_REQUEST:
        hci_event_user_confirmation_request_get_bd_addr(packet, addr);
        if (pairing && bd_addr_cmp(addr, peer) == 0) gap_ssp_confirmation_response(addr);
        else gap_ssp_confirmation_negative(addr);
        break;
    case HCI_EVENT_DISCONNECTION_COMPLETE:
        last_reason = hci_event_disconnection_complete_get_reason(packet);
        break;
    case GAP_EVENT_INQUIRY_RESULT:
        if (state == SEARCHING) add_found(packet);
        break;
    case GAP_EVENT_INQUIRY_COMPLETE:
        if (state != SEARCHING) break;
        enter(NAMING);
        ask_names();
        break;
    case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE: {
        hci_event_remote_name_request_complete_get_bd_addr(packet, addr);
        bool ok = hci_event_remote_name_request_complete_get_status(packet) == ERROR_CODE_SUCCESS;
        const uint8_t *name = (const uint8_t *)hci_event_remote_name_request_complete_get_remote_name(packet);
        if (ok)
            for (int i = 0; i < found_count; i++)
                if (bd_addr_cmp(found[i].addr, addr) == 0) copy_name(found[i].name, name, 248);
        int i = known_find(&known, addr);
        if (ok && i >= 0 && state == CONNECTED) {
            char clean[KNOWN_NAME];
            copy_name(clean, name, 248);
            if (clean[0] && strcmp(clean, known.devices[i].name)) {
                strcpy(known.devices[i].name, clean);
                save_known();
                printf("These headphones are called %s\n", clean);
            }
        }
        if (state == NAMING) ask_names();
        break;
    }
    default:
        break;
    }
}

static void set_up_encoder(const uint8_t *packet) {
    btstack_sbc_channel_mode_t mode;
    switch (a2dp_subevent_signaling_media_codec_sbc_configuration_get_channel_mode(packet)) {
    case AVDTP_CHANNEL_MODE_JOINT_STEREO: mode = SBC_CHANNEL_MODE_JOINT_STEREO; break;
    case AVDTP_CHANNEL_MODE_DUAL_CHANNEL: mode = SBC_CHANNEL_MODE_DUAL_CHANNEL; break;
    case AVDTP_CHANNEL_MODE_MONO: mode = SBC_CHANNEL_MODE_MONO; break;
    default: mode = SBC_CHANNEL_MODE_STEREO; break;
    }
    encoder = btstack_sbc_encoder_bluedroid_init_instance(&encoder_state);
    encoder->configure(
        &encoder_state, SBC_MODE_STANDARD,
        a2dp_subevent_signaling_media_codec_sbc_configuration_get_block_length(packet),
        a2dp_subevent_signaling_media_codec_sbc_configuration_get_subbands(packet),
        (btstack_sbc_allocation_method_t)(a2dp_subevent_signaling_media_codec_sbc_configuration_get_allocation_method(packet) - 1),
        a2dp_subevent_signaling_media_codec_sbc_configuration_get_sampling_frequency(packet),
        a2dp_subevent_signaling_media_codec_sbc_configuration_get_max_bitpool_value(packet), mode);
}

static void on_a2dp(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_A2DP_META) return;
    uint8_t status;
    bd_addr_t addr;
    switch (hci_event_a2dp_meta_get_subevent_code(packet)) {
    case A2DP_SUBEVENT_SIGNALING_CONNECTION_ESTABLISHED:
        a2dp_subevent_signaling_connection_established_get_bd_addr(packet, addr);
        status = a2dp_subevent_signaling_connection_established_get_status(packet);
        if (status) {
            gone(status);
            break;
        }
        a2dp_cid = a2dp_subevent_signaling_connection_established_get_a2dp_cid(packet);
        if (state != CONNECTING || bd_addr_cmp(addr, peer)) { // the headphones called us
            if (known_find(&known, addr) < 0) {
                printf("Refused a connection from a device that is not paired\n");
                enter(LEAVING);
                a2dp_source_disconnect(a2dp_cid);
                break;
            }
            bd_addr_copy(peer, addr);
            pairing = false;
            enter(CONNECTING);
        }
        break;
    case A2DP_SUBEVENT_SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION:
        set_up_encoder(packet);
        break;
    case A2DP_SUBEVENT_STREAM_ESTABLISHED:
        if (state != CONNECTING) break; // already reported as a failed connection
        status = a2dp_subevent_stream_established_get_status(packet);
        if (status) {
            printf("! The headphones refused the sound connection (0x%02x)\n", status);
            if (a2dp_cid) a2dp_source_disconnect(a2dp_cid);
            break;
        }
        stream_open = true;
        changing = false;
        connection_ready();
        update_stream();
        break;
    case A2DP_SUBEVENT_STREAM_STARTED:
        changing = false;
        start_sending();
        break;
    case A2DP_SUBEVENT_STREAMING_CAN_SEND_MEDIA_PACKET_NOW:
        if (streaming && packet_waiting) send_packet();
        break;
    case A2DP_SUBEVENT_STREAM_SUSPENDED:
        changing = false;
        stop_sending();
        break;
    case A2DP_SUBEVENT_STREAM_RELEASED:
        stream_open = changing = false;
        stop_sending();
        break;
    case A2DP_SUBEVENT_SIGNALING_CONNECTION_RELEASED:
        gone(0);
        break;
    default:
        break;
    }
}

static void on_avrcp(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
    switch (packet[2]) {
    case AVRCP_SUBEVENT_CONNECTION_ESTABLISHED:
        if (avrcp_subevent_connection_established_get_status(packet)) break;
        avrcp_cid = avrcp_subevent_connection_established_get_avrcp_cid(packet);
        avrcp_target_support_event(avrcp_cid, AVRCP_NOTIFICATION_EVENT_PLAYBACK_STATUS_CHANGED);
        avrcp_controller_enable_notification(avrcp_cid, AVRCP_NOTIFICATION_EVENT_VOLUME_CHANGED);
        volume_waiting = true;
        break;
    case AVRCP_SUBEVENT_CONNECTION_RELEASED:
        avrcp_cid = 0;
        volume_works = false;
        break;
    default:
        break;
    }
}

static void on_button(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
    if (packet[2] == AVRCP_SUBEVENT_PLAY_STATUS_QUERY) {
        avrcp_target_play_status(avrcp_cid, 0xFFFFFFFF, 0xFFFFFFFF,
                                 want_sound ? AVRCP_PLAYBACK_STATUS_PLAYING : AVRCP_PLAYBACK_STATUS_PAUSED);
        return;
    }
    if (packet[2] != AVRCP_SUBEVENT_OPERATION || !avrcp_subevent_operation_get_button_pressed(packet)) return;
    switch (avrcp_subevent_operation_get_operation_id(packet)) {
    case AVRCP_OPERATION_ID_PLAY: callbacks->button(BUTTON_PLAY); break;
    case AVRCP_OPERATION_ID_PAUSE:
    case AVRCP_OPERATION_ID_STOP: callbacks->button(BUTTON_PAUSE); break;
    case AVRCP_OPERATION_ID_FORWARD: callbacks->button(BUTTON_FORWARD); break;
    case AVRCP_OPERATION_ID_BACKWARD: callbacks->button(BUTTON_BACK); break;
    default: break;
    }
}

static void on_headset(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
    if (packet[2] == AVRCP_SUBEVENT_SET_ABSOLUTE_VOLUME_RESPONSE) {
        volume_works = avrcp_subevent_set_absolute_volume_response_get_command_type(packet) == AVRCP_CTYPE_RESPONSE_ACCEPTED;
        if (volume_works) headset_volume = avrcp_subevent_set_absolute_volume_response_get_absolute_volume(packet) & 0x7F;
    } else if (packet[2] == AVRCP_SUBEVENT_NOTIFICATION_VOLUME_CHANGED) {
        uint32_t before = headset_volume;
        headset_volume = avrcp_subevent_notification_volume_changed_get_absolute_volume(packet);
        // Soon after a change from here, it is only the headphones rounding it to one of their steps
        if (!volume_works || volume_waiting || now_ms() - volume_sent_at < VOLUME_SETTLE_MS || headset_volume == before) return;
        wanted_volume = (int)(headset_volume * 100 + 63) / 127;
        callbacks->volume(wanted_volume);
    }
}

static void tick(btstack_timer_source_t *timer) {
    btstack_run_loop_set_timer(timer, TICK_MS);
    btstack_run_loop_add_timer(timer);
    uint32_t waited = now_ms() - state_since;
    static uint32_t asked_since;
    switch (state) {
    case IDLE:
        if (retrying && (int32_t)(now_ms() - retry_at) >= 0) retry();
        break;
    case CONNECTING:
        if (a2dp_cid && !stream_open && asked_since != state_since && waited > 3000) {
            asked_since = state_since;
            // If the headphones called us but set up no sound, do it for them. Refused if under way.
            a2dp_source_establish_stream(peer, &a2dp_cid);
        }
        if (waited > (pairing ? PAIR_TIMEOUT_MS : CONNECT_TIMEOUT_MS)) {
            printf("No answer from %s\n", name_of(peer));
            if (!a2dp_cid || a2dp_source_disconnect(a2dp_cid)) gone(ERROR_CODE_CONNECTION_TIMEOUT);
            else enter(LEAVING);
        }
        break;
    case LEAVING:
        if (waited > 5000) gone(0);
        break;
    case CONNECTED: {
        int i = known_find(&known, peer);
        if (asked_since != state_since && waited > 2000) {
            asked_since = state_since;
            if (!avrcp_cid) avrcp_connect(peer, &avrcp_cid); // for the buttons
            if (i >= 0 && !known.devices[i].name[0]) gap_remote_name_request(peer, 0, 0);
        }
        if (volume_waiting && avrcp_cid && // refused while another command is under way, so it tries again
            avrcp_controller_set_absolute_volume(avrcp_cid, (uint8_t)((wanted_volume * 127 + 50) / 100)) == ERROR_CODE_SUCCESS) {
            volume_waiting = false;
            volume_sent_at = now_ms();
        }
        update_stream();
        break;
    }
    default:
        break;
    }
}

void headphones_start(const headphones_callbacks_t *with) {
    static uint8_t source_record[150], target_record[200], controller_record[200], id_record[100];
    callbacks = with;

    l2cap_init();
    a2dp_source_init();
    a2dp_source_register_packet_handler(on_a2dp);
    avdtp_stream_endpoint_t *endpoint = a2dp_source_create_stream_endpoint(
        AVDTP_AUDIO, AVDTP_CODEC_SBC, sbc_capabilities, sizeof sbc_capabilities, sbc_configuration, sizeof sbc_configuration);
    if (!endpoint) panic("no stream endpoint");
    avdtp_set_preferred_sampling_frequency(endpoint, RATE);
    seid = avdtp_local_seid(endpoint);

    avrcp_init();
    avrcp_register_packet_handler(on_avrcp);
    avrcp_target_init();
    avrcp_target_register_packet_handler(on_button);
    avrcp_controller_init();
    avrcp_controller_register_packet_handler(on_headset);

    sdp_init();
    a2dp_source_create_sdp_record(source_record, sdp_create_service_record_handle(), AVDTP_SOURCE_FEATURE_MASK_PLAYER, NULL, NULL);
    sdp_register_service(source_record);
    avrcp_target_create_sdp_record(target_record, sdp_create_service_record_handle(),
                                   AVRCP_FEATURE_MASK_CATEGORY_PLAYER_OR_RECORDER, NULL, NULL);
    sdp_register_service(target_record);
    avrcp_controller_create_sdp_record(controller_record, sdp_create_service_record_handle(),
                                       AVRCP_FEATURE_MASK_CATEGORY_MONITOR_OR_AMPLIFIER, NULL, NULL);
    sdp_register_service(controller_record);
    device_id_create_sdp_record(id_record, sdp_create_service_record_handle(), DEVICE_ID_VENDOR_ID_SOURCE_BLUETOOTH,
                                BLUETOOTH_COMPANY_ID_BLUEKITCHEN_GMBH, 1, 1);
    sdp_register_service(id_record);

    hci_set_master_slave_policy(0);
    hci_set_inquiry_mode(INQUIRY_MODE_RSSI_AND_EIR);
    gap_set_local_name("Podcast Player");
    gap_set_class_of_device(0x200408);
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    gap_ssp_set_auto_accept(0);
    gap_set_bondable_mode(0);    // only while the user is pairing
    gap_discoverable_control(0); // the player does the searching
    gap_set_page_timeout(0x2000); // give up calling after 5 s
    gap_set_link_supervision_timeout(8000); // 5 s: if power is cut, the headphones notice sooner
    gap_connectable_control(1);  // paired headphones may call when switched on

    hci_registration.callback = on_hci;
    hci_add_event_handler(&hci_registration);
    btstack_run_loop_set_timer_handler(&tick_timer, tick);
    btstack_run_loop_set_timer(&tick_timer, TICK_MS);
    btstack_run_loop_add_timer(&tick_timer);
    hci_power_control(HCI_POWER_ON);
}

// Commands

static bool off(void) {
    if (!radio_on) printf("Bluetooth is still starting\n");
    return !radio_on;
}

bool headphones_ready(void) { return radio_on; }
bool headphones_connected(void) { return state == CONNECTED; }

headphones_state_t headphones_state(void) {
    switch (state) {
    case SEARCHING:
    case NAMING: return HEADPHONES_SEARCHING;
    case CONNECTING: return pairing ? HEADPHONES_PAIRING : HEADPHONES_CONNECTING;
    case CONNECTED: return HEADPHONES_CONNECTED;
    case LEAVING: // closing one connection to start something else
        return then == THEN_PAIR ? HEADPHONES_PAIRING : then == THEN_FIND ? HEADPHONES_SEARCHING
               : then == THEN_CONNECT ? HEADPHONES_CONNECTING : HEADPHONES_OFF;
    default: return HEADPHONES_OFF;
    }
}

int headphones_paired_count(void) { return (int)known.count; }
const char *headphones_paired_name(int i) { return (uint32_t)i < known.count ? name_of(known.devices[i].addr) : ""; }
bool headphones_paired_connected(int i) {
    return (uint32_t)i < known.count && state == CONNECTED && bd_addr_cmp(known.devices[i].addr, peer) == 0;
}
bool headphones_paired_working(int i) {
    return (uint32_t)i < known.count && !(rejected && bd_addr_cmp(known.devices[i].addr, rejected_addr) == 0);
}
int headphones_found_count(void) { return found_count; }
const char *headphones_found_name(int i) {
    return i < found_count ? found[i].name[0] ? found[i].name : bd_addr_to_str(found[i].addr) : "";
}
int headphones_found_signal(int i) { return i < found_count ? found[i].rssi : -100; }

void headphones_find(void) {
    if (off()) return;
    if (state == SEARCHING || state == NAMING) {
        printf("Already searching\n");
        return;
    }
    then = THEN_FIND;
    leave();
}

void headphones_pair(int number) {
    if (off()) return;
    if (number < 1 || number > found_count) {
        printf("There is no number %d. Type: find\n", number);
        return;
    }
    bd_addr_copy(then_addr, found[number - 1].addr);
    then = THEN_PAIR;
    leave();
}

void headphones_connect(int number) {
    if (off()) return;
    if (known.count == 0) {
        printf("No headphones are paired. Type: find\n");
    } else if (number == 0) {
        if (state == CONNECTED) printf("Already connected to %s\n", name_of(peer));
        else if (state == IDLE) start_retrying(0);
    } else if (number < 0 || (uint32_t)number > known.count) {
        printf("There is no number %d. Type: list\n", number);
    } else if (state == CONNECTED && bd_addr_cmp(known.devices[number - 1].addr, peer) == 0) {
        printf("Already connected to %s\n", name_of(peer));
    } else {
        bd_addr_copy(then_addr, known.devices[number - 1].addr);
        then = THEN_CONNECT;
        leave();
    }
}

void headphones_disconnect(void) {
    if (off()) return;
    if (!a2dp_cid) printf("Not connected\n");
    then = THEN_NOTHING;
    leave();
}

void headphones_forget(int number) {
    if (off()) return;
    if (number < 0 || (uint32_t)number > known.count) {
        printf("There is no number %d. Type: list\n", number);
        return;
    }
    then = THEN_NOTHING;
    if (number == 0) {
        gap_delete_all_link_keys();
        known.count = 0;
        leave();
        printf("Forgot all headphones\n");
    } else {
        known_device_t device = known.devices[number - 1];
        gap_drop_link_key_for_bd_addr(device.addr);
        known_remove(&known, number - 1);
        if (a2dp_cid && bd_addr_cmp(device.addr, peer) == 0) leave();
        printf("Forgot %s\n", device.name[0] ? device.name : "unnamed headphones");
    }
    save_known();
}

void headphones_print_paired(void) {
    if (known.count == 0) printf("No headphones are paired\n");
    for (uint32_t i = 0; i < known.count; i++)
        printf("  %" PRIu32 ". %s%s\n", i + 1, name_of(known.devices[i].addr),
               state == CONNECTED && bd_addr_cmp(known.devices[i].addr, peer) == 0 ? " [connected]"
               : rejected && bd_addr_cmp(known.devices[i].addr, rejected_addr) == 0 ? " [needs pairing again]" : "");
}

void headphones_print_status(void) {
    static const char *const names[] = {"not connected", "searching", "searching", "connecting to", "connected to", "disconnecting from"};
    printf("Headphones: %s%s%s\n", names[state], state >= CONNECTING ? " " : "", state >= CONNECTING ? name_of(peer) : "");
    if (state == CONNECTED) {
        printf("Sound: %s, radio delays: %" PRIu32 "\n", streaming ? "sending" : "paused", delays);
        if (headset_volume != 255) printf("Volume on the headphones: %" PRIu32 "%%, %s\n", (headset_volume * 100 + 63) / 127,
                                          volume_works ? "set by the player" : "separate from the player's");
    }
}
