#pragma once

void bg_log_init(void);
void bg_log_poll(void);
u32 bg_clock_ms(u32 tick);
void mcu_init(void);
void mcu_poll(u8 network_state);
u32 bg_log_drops(void);

extern u8 bg_onoff;
extern u16 bg_fade_ds;
bool bg_power(u8 command);
bool bg_switch(u8 command);

extern u8 bg_level, bg_hue, bg_sat, bg_color_mode;
extern u16 bg_remaining, bg_mired;
bool bg_level_cmd(u8 cmd,const u8 *p,u16 len);
bool bg_color_cmd(u8 cmd,const u8 *p,u16 len);

extern u8 bg_chip, bg_order;
extern u16 bg_pixels;
u8 bg_strip_write(u16 attr,const u8 *p,bool apply);
