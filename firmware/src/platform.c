#include "platform.h"
#include <stdio.h>
#include "btstack_tlv.h"
#include "pico/stdlib.h"

uint32_t platform_ms(void) { return to_ms_since_boot(get_absolute_time()); }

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
