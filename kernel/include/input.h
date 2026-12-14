#ifndef KERNOS_INPUT_H
#define KERNOS_INPUT_H

#include "process_api.h"

typedef struct
{
    uint8_t keys[32];
    uint32_t buttons;
} input_source_t;

void input_key (input_source_t *source,
                uint8_t position,
                unsigned flags);
void input_pointer (input_source_t *source,
                    user_event_t event);
void input_release (input_source_t *source);
int input_key_held (uint8_t position);
unsigned input_modifiers (void);
uint32_t input_buttons (void);

#endif
