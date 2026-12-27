// Included in controls.m. Device mappings are bound to endpoint ID, MIDI
// channel and control. Install profiles explicitly, never on hot-plug.
static MIDIPortRef ledPort;
static NSString *mapKey(int channel,NSString *kind,int control) {
    return [NSString stringWithFormat:@"Channel %d · %@ %d",channel,kind,control];
}
static NSArray *lookupBinding(NSString *name) {
    for (NSArray *b in targets) if ([b[3] isEqual:name]) return b;
    return nil;
}
static void clearLamps(Controller *device);
static void releaseBindings(Controller *device) {
    clearLamps(device);
    for (NSString *key in device.pressed) {
        NSArray *b=lookupBinding(device.mappings[key]);
        if (b && ([b[0] isEqual:@"censor"] || [b[0] isEqual:@"platter"])) sendControl(b,NO,0);
    }
    [device.pressed removeAllObjects];
}
static void assign(NSMutableDictionary *map,int channel,NSString *kind,int control,NSString *op,int d,int value) {
    for(NSArray *b in targets) if([b[0] isEqual:op] && [b[1] intValue]==d && [b[2] intValue]==value) {
        map[mapKey(channel,kind,control)]=b[3];
        return;
    }
}
BOOL dj_apply_profile(int model,int channel) {
    if(!selected || channel<1 || channel>16 || model<0 || model>4) return NO;
    learning=-1;
    releaseBindings(selected);
    selected.backup=[selected.mappings copy];
    NSMutableDictionary *map=selected.mappings;
    if(model<4) {
        // AlphaTheta CDJ-3000 MIDI Message List, pp. 3–5 (hex numbers).
        int d=model;
        NSArray *notes=@[@[@0,@"play"],@[@1,@"cue"],@[@2,@"seek",@5],@[@3,@"seek",@-5],
                         @[@4,@"row",@1],@[@5,@"row",@-1],@[@6,@"quantize"],@[@9,@"pitchReset"],
                         @[@0xb,@"lock"],@[@0x11,@"load"],@[@0x16,@"sync"],@[@0x17,@"platter"],
                         @[@0x18,@"censor"],@[@0x19,@"reverse"],@[@0x23,@"in"],@[@0x24,@"out"],
                         @[@0x25,@"reloop"],@[@0x48,@"syncKey"],@[@0x49,@"shiftKey",@1],
                         @[@0x4a,@"shiftKey",@-1],@[@0x4b,@"shiftKey"]];
        for (NSArray *note in notes) assign(map,channel,@"Note",[note[0] intValue],note[1],
            [note[1] isEqual:@"row"]?0:d,note.count==3?[note[2] intValue]:0);
        for(int i=0;i<8;i++) assign(map,channel,@"Note",0x1b+i,@"hot",d,i);
        assign(map,channel,@"CC",0x10,@"faderPlatter",d,0);
        assign(map,channel,@"CC",0x1c,@"faderNeedle",d,0);
        assign(map,channel,@"CC",0x1d,@"faderPitch",d,0);
        assign(map,channel,@"CC",0x30,@"faderRim",d,0);
        assign(map,channel,@"CC",0x4f,@"faderBrowse",0,0);
        for(int i=0;i<7;i++) for(int rev=0;rev<2;rev++)
            assign(map,channel,@"Note",0x3a+2*i+rev,@"jump",d,(1<<i)*(rev?-1:1));
    } else {
        // AlphaTheta DJM-A9 MIDI Message List, pp. 2–4. Deck order 1–4.
        int strips[][4]={{4,3,2,5},{9,8,7,0x0a},{0x15,0x0f,0x0e,0x16},{0x52,0x5c,0x51,0x53}};
        for(int d=0;d<4;d++) {
            for(int k=0;k<3;k++) assign(map,channel,@"CC",strips[d][k],@"eq",d,k);
            assign(map,channel,@"CC",strips[d][3],@"filter",d,0);
            assign(map,channel,@"CC",0x11+d,@"faderGain",d,0);
            assign(map,channel,@"Note",0x0a+d,@"monitor",d,0);
        }
        assign(map,channel,@"CC",0x0b,@"faderX",0,0);
        assign(map,channel,@"CC",0x18,@"faderMain",0,0);
        assign(map,channel,@"CC",0x1a,@"faderPhones",0,0);
        assign(map,channel,@"CC",0x1b,@"faderBlend",0,0);
    }
    saveMap();
    return YES;
}
BOOL dj_undo_profile(void) {
    if (!selected.backup) return NO;
    releaseBindings(selected);
    selected.mappings=[selected.backup mutableCopy];
    selected.backup=nil;
    saveMap();
    return YES;
}
NSArray *dj_led_destinations(void) {
    NSMutableArray *items=[NSMutableArray arrayWithObject:@[@"Off",@0]];
    for(ItemCount i=0;i<MIDIGetNumberOfDestinations();i++) {
        MIDIEndpointRef dst=MIDIGetDestination(i);
        CFStringRef name=NULL;
        MIDIObjectGetStringProperty(dst,kMIDIPropertyDisplayName,&name);
        [items addObject:@[CFBridgingRelease(name)?:@"MIDI output",@(dst)]];
    }
    return items;
}
uint32_t dj_led_destination(void) { return selected.destination; }
static BOOL sendLamp(MIDIEndpointRef dst,int channel,int note,int velocity) {
    if (!ledPort || !dst || channel<1 || channel>16 || note<0 || note>127) return NO;
    MIDIEventList list;
    MIDIEventPacket *p=MIDIEventListInit(&list,kMIDIProtocol_1_0);
    UInt32 msg=0x20900000 | ((channel-1)<<16) | (note<<8) | velocity;
    return MIDIEventListAdd(&list,sizeof list,p,0,1,&msg) && !MIDISendEventList(ledPort,dst,&list);
}
static void clearLamps(Controller *device) {
    for (NSString *key in device.lamps) {
        int channel,note;
        if ([device.lamps[key] boolValue] && sscanf(key.UTF8String,"Channel %d · Note %d",&channel,&note)==2)
            sendLamp(device.destination,channel,note,0);
    }
    [device.lamps removeAllObjects];
}
void dj_led_bind(uint32_t destination) {
    if (!selected) return;
    clearLamps(selected);
    selected.destination=destination;
}
static void refreshLamps(void) {
    for(Controller *device in connected.allValues) {
        if(!device.destination) continue;
        for(NSString *key in device.mappings) {
            int channel,note;
            if (sscanf(key.UTF8String,"Channel %d · Note %d",&channel,&note)!=2) continue;
            NSArray *b=lookupBinding(device.mappings[key]);
            if(!b) continue;
            NSString *op=b[0];
            int di=[b[1] intValue],slot=[b[2] intValue],on=0;
            if([op isEqual:@"play"]) on=dj_deck_is_playing(di);
            else if([op isEqual:@"sync"]) on=dj_deck_is_synced(di);
            else if([op isEqual:@"lock"]) on=dj_deck_is_key_lock(di);
            else if([op isEqual:@"loop"]) on=dj_deck_loop_active(di);
            else if([op isEqual:@"quantize"]) on=dj_deck_is_snap(di);
            else if([op isEqual:@"hot"]) on=dj_deck_hot_cue_norm(di,slot)>=0;
            else if([op isEqual:@"monitor"]) on=dj_cue_enabled(di);
            else if([op isEqual:@"stem"] && slot>=1 && slot<=4)
                on=dj_stem_status(di)==100 && !(dj_stem_mask(di)&(1<<(slot-1)));
            else continue;
            if ([device.lamps[key] isEqual:@(on)]) continue;
            if (sendLamp(device.destination,channel,note,on?127:0)) device.lamps[key]=@(on);
        }
    }
}
