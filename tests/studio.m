// Use a real CoreMIDI virtual endpoint, isolated storage and no external audio.
#import "../csrc/controls.m"
#import "../csrc/studio.m"
#import <assert.h>
static void deliver(MIDIEndpointRef src,UInt32 word) {
    MIDIEventList list;
    MIDIEventPacket *packet=MIDIEventListInit(&list,kMIDIProtocol_1_0);
    assert(MIDIEventListAdd(&list,sizeof(list),packet,0,1,&word));
    assert(!MIDIReceivedEventList(src,&list));
    [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.12]];
}
int main(void) {
    @autoreleasepool {
        dj_start_controls();
        assert(keys.count>120 && [keys[chord(13,0)][0] isEqual:@"play"]);
        assert([keys[chord(1,0)][1] intValue]==1 && [keys[chord(49,0)][0] isEqual:@"both"]);
        assert([keys[chord(40,Shift)][0] isEqual:@"in"]);
        assert([keys[chord(40,0)][0] isEqual:@"cueIn"]);
        assert([keys[chord(29,Option|Command)][2] intValue]==16);
        assert(dj_target_names().count==89);
        assert([mixerKeys[chord(36,0)][0] isEqual:@"play"]);
        assert([mixerKeys[chord(47,Option)][0] isEqual:@"kill"]);
        assert([mixerKeys[chord(42,0)][2] intValue]==1);
        preset(2);
        brand=@"Custom";
        colors[44]=0x0088DD;
        NSURL *file=[NSURL fileURLWithPath:dj_store_file(@"Skin.json")];
        assert([skinData() writeToURL:file atomically:YES]);
        preset(0);
        dj_init_skin();
        assert([brand isEqual:@"Custom"] && mono && !radius && colors[44]==0x0088DD);
        for (NSString *bad in @[@"null",@"[]",@"{}",@"{\"colors\":false}",@"{\"version\":1,\"brand\":[]}"]) {
            assert([bad writeToURL:file atomically:YES encoding:NSUTF8StringEncoding error:nil]);
            assert(!readSkin(file) && [brand isEqual:@"Custom"]);
        }
        assert(outputs().count>=1);
        MIDIEndpointRef src=0;
        assert(!MIDISourceCreateWithProtocol(client,CFSTR("Sanguine loopback"),kMIDIProtocol_1_0,&src));
        NSArray *item=nil;
        for(NSArray *dev in dj_midi_devices()) if([dev[1] unsignedIntValue]==src) item=dev;
        assert(item && dj_connect(item));
        dj_learn(0);
        deliver(src,0x20903c7f);
        assert(dj_learning()==-1 && [dj_mapping(0) isEqual:@"Channel 1 · Note 60"]);
        assert(!events.count);
        deliver(src,0x20803c40);
        deliver(src,0x20903c7f);
        deliver(src,0x20903c7f);
        assert(events.count==1 && [events[0][0] isEqual:@"both"]);
        dj_learn(1);
        deliver(src,0x20b13100);
        deliver(src,0x20b1316f);
        assert(events.count==2 && [events[1][0] isEqual:@"faderX"] && [events[1][2] intValue]==111);
        dj_connect(nil);
        deviceMaps=[NSMutableDictionary dictionaryWithContentsOfFile:dj_store_file(@"Controllers.plist")];
        assert(dj_connect(item) && [dj_mapping(1) isEqual:@"Channel 2 · CC 49"]);
        MIDIEndpointRef right=0;
        assert(!MIDISourceCreateWithProtocol(client,CFSTR("Right deck"),kMIDIProtocol_1_0,&right));
        for(NSArray *dev in dj_midi_devices()) if([dev[1] unsignedIntValue]==right) assert(dj_connect(dev));
        assert(connected.count==2);
        dj_learn(29);
        deliver(src,0x20b1317f);
        assert(dj_learning()==29 && [events.lastObject[0] isEqual:@"faderX"]);
        deliver(right,0x20903c7f);
        deliver(right,0x20803c00);
        deliver(right,0x20903c7f);
        assert([events.lastObject[0] isEqual:@"play"] && [events.lastObject[1] intValue]==1);
        deliver(src,0x20903c7f);
        assert([events.lastObject[0] isEqual:@"both"]);
        dj_learn(2);
        deliver(right,0x20e00101);
        deliver(right,0x20e00040);
        assert([events.lastObject[0] isEqual:@"faderMain"] && [events.lastObject[2] intValue]==64);
        dj_learn(85);
        deliver(right,0x2090407f);
        deliver(right,0x20804000);
        deliver(right,0x2090407f);
        assert([events.lastObject[0] isEqual:@"stem"] && [events.lastObject[1] intValue]==1 && [events.lastObject[2] intValue]==4);
        MIDIEndpointDispose(right);
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.4]];
        assert(connected.count==1 && [dj_midi_id() isEqual:item[2]]);
        dj_forget(1);
        assert([dj_mapping(1) isEqual:@"Unassigned"]);
        dj_connect(nil);
        MIDIEndpointDispose(src);
        printf("PASS %lu standard and %lu Play bindings, %lu MIDI targets, two MIDI inputs, hot unplug, persistence and skin validation\n",keys.count,mixerKeys.count,targets.count);
    }
}
