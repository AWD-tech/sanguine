#pragma once
#import <Foundation/Foundation.h>
NSString *dj_store_file(NSString *name);
void dj_init_skin(void);
void dj_refresh_controls(void);
int dj_key_layout(void);
void dj_set_layout(int mode);
NSArray *dj_midi_devices(void);
NSArray *dj_target_names(void);
NSString *dj_midi_id(void);
BOOL dj_connect(NSArray *item);
NSString *dj_mapping(int index);
void dj_learn(int index);
void dj_forget(int index);
int dj_set_output(uint32_t device);
int dj_learning(void);
BOOL dj_connected(NSString *identifier);
