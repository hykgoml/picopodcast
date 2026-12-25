#include "platform.h"
#include <malloc.h>
#include <stdio.h>
#include <unistd.h>
#include "btstack_tlv.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"
#include "tusb.h"

uint32_t platform_ms(void) { return to_ms_since_boot(get_absolute_time()); }

// Without its cable the player only sees that USB has gone quiet, as it does when the Mac is
// asleep. The difference is whether the cable still brings power.
bool platform_computer(void) {
    return tud_mounted() && (!tud_suspended() || cyw43_arch_gpio_get(CYW43_WL_GPIO_VBUS_PIN));
}

uint32_t platform_memory(void) {
    extern char __StackLimit; // where the heap must end
    return (uint32_t)(&__StackLimit - (char *)sbrk(0)) + (uint32_t)mallinfo().fordblks;
}

void platform_idle(void) { busy_wait_us(20); }

bool platform_load(uint32_t tag, void *to, int size) {
    const btstack_tlv_t *tlv;
    void *context;
    btstack_tlv_get_instance(&tlv, &context);
    return tlv && tlv->get_tag(context, tag, NULL, 0) == size &&
           tlv->get_tag(context, tag, to, (uint32_t)size) == size;
}

void platform_save(uint32_t tag, const void *from, int size) {
    const btstack_tlv_t *tlv;
    void *context;
    btstack_tlv_get_instance(&tlv, &context);
    if (!tlv || tlv->store_tag(context, tag, from, (uint32_t)size)) printf("! Could not save to flash\n");
}
