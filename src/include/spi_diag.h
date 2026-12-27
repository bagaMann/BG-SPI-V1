#pragma once

void bg_log_init(void);
void bg_log_poll(void);
u32 bg_clock_ms(u32 tick);
void mcu_init(void);
void mcu_poll(u8 network_state);
u32 bg_log_drops(void);

extern u8 bg_onoff;
bool bg_switch(u8 command);
