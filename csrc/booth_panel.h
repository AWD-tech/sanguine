// Studio's hardware, cue and relative-vinyl pages. Native controls follow
// the Mac's accessibility and appearance preferences.
- (void)buildHardware:(NSView *)v {
    label(v,@"Controllers",26,12,230,20);
    [self button:@"Booth setup…" in:v x:267 y:5 w:140 action:@selector(booth:)];
    [self button:@"Audio MIDI Setup…" in:v x:411 y:5 w:187 action:@selector(setup:)];
    [self button:@"Refresh" in:v x:603 y:5 w:110 action:@selector(rescan:)];
    label(v,@"MIDI input",26,61,140,13);
    input=[self menu:v x:179 y:54 w:534 action:@selector(connect:)];
    label(v,@"Marked inputs stay active. Select any of them to change its mappings.",183,90,535,12);
    label(v,@"Device preset",26,134,140,13);
    profile=[self menu:v x:179 y:127 w:233 action:NULL];
    [profile addItemsWithTitles:@[@"CDJ-3000 · Deck 1",@"CDJ-3000 · Deck 2",@"CDJ-3000 · Deck 3",@"CDJ-3000 · Deck 4",@"DJM-A9 · Channels 1–4"]];
    channel=[self menu:v x:418 y:127 w:104 action:NULL];
    for(int i=1;i<=16;i++) [channel addItemWithTitle:[NSString stringWithFormat:@"Ch %d",i]];
    applyPreset=[self button:@"Apply" in:v x:527 y:124 w:94 action:@selector(presetMap:)];
    undoPreset=[self button:@"Undo" in:v x:623 y:124 w:90 action:@selector(undoMap:)];
    profileInfo=label(v,@"Applying a preset replaces its MIDI controls. Undo restores the previous map.",183,165,535,12);
    label(v,@"Manual mapping",26,209,360,17);
    label(v,@"Action",26,250,140,13);
    target=[self menu:v x:179 y:243 w:534 action:@selector(pick:)];
    [target addItemsWithTitles:dj_target_names()];
    label(v,@"Assignment",26,294,140,13);
    mapping=label(v,@"",184,294,305,13);
    learnButton=[self button:@"Learn" in:v x:493 y:284 w:109 action:@selector(learn:)];
    forgetButton=[self button:@"Forget" in:v x:605 y:284 w:107 action:@selector(forget:)];
    label(v,@"Learn a knob, fader, platter or pad. Mappings save for each device.",183,327,531,12);
    label(v,@"Pad lights",26,373,140,13);
    lamps=[self menu:v x:179 y:366 w:534 action:@selector(feedback:)];
    label(v,@"Optional output for controllers accepting LED feedback on matching MIDI notes.",183,404,535,12);
    [self button:@"Open deck display" in:v x:22 y:449 w:185 action:@selector(displayDecks:)];
    label(v,@"Move the display to a second Mac screen. CDJ onboard screens require HID.",218,456,501,12);
}
- (void)booth:(id)sender {
    NSAlert *a=[NSAlert new];
    a.messageText=@"Connecting players and a mixer";
    a.informativeText=@"1. Connect USB and install the manufacturer's Mac audio driver if needed. On each CDJ-3000 choose Source → Control Mode. On the DJM-A9 enable MIDI.\n\n2. Select each input, choose the matching preset, MIDI channel and deck, then click Apply. Use different channels on shared inputs. Set CUE buttons to Trigger. Use Learn for other MIDI gear.\n\n3. In Cue, assign separate outputs or use a DJ splitter. Start with levels down. For separate devices, create an Aggregate Device in Audio MIDI Setup.\n\n4. Use Vinyl for relative timecode from a stereo phono preamp or mixer. Sanguine uses MIDI control and an external Mac display. Proprietary CDJ HID is unavailable.";
    [a beginSheetModalForWindow:panel completionHandler:nil];
}
- (void)presetMap:(id)sender {
    if(dj_apply_profile((int)profile.indexOfSelectedItem,(int)channel.indexOfSelectedItem+1)) {
        profileInfo.stringValue=[NSString stringWithFormat:@"%@ saved on MIDI channel %ld.",profile.title,channel.indexOfSelectedItem+1];
        [self refreshMapping];
    }
}
- (void)undoMap:(id)sender {
    profileInfo.stringValue=dj_undo_profile()?@"Previous mappings restored.":@"No earlier preset for this input in this session.";
    [self refreshMapping];
}
- (void)feedback:(id)sender {
    NSInteger i=lamps.indexOfSelectedItem;
    if (i>=0 && i<destinations.count) dj_led_bind([destinations[i][1] unsignedIntValue]);
}
- (void)displayDecks:(id)sender {
    if (!displayWindow) {
        NSRect frame=NSMakeRect(0,0,720,442);
        displayWindow=[[NSWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
        displayWindow.title=@"Sanguine · Booth";
        displayWindow.releasedWhenClosed=NO;
        displayWindow.contentMinSize=frame.size;
        displayWindow.contentView=[[StudioView alloc] initWithFrame:frame];
        [displayWindow center];
        for (int i=0;i<4;i++) {
            deckTitles[i]=label(displayWindow.contentView,@"",22,18+i*108,674,21);
            deckTitles[i].lineBreakMode=NSLineBreakByTruncatingTail;
            deckTitles[i].autoresizingMask=NSViewWidthSizable;
            deckData[i]=label(displayWindow.contentView,@"",22,53+i*108,674,17);
            deckData[i].font=[NSFont monospacedDigitSystemFontOfSize:17 weight:NSFontWeightMedium];
            deckBars[i]=[[NSProgressIndicator alloc] initWithFrame:NSMakeRect(22,81+i*108,674,10)];
            deckBars[i].autoresizingMask=NSViewWidthSizable;
            deckBars[i].indeterminate=NO;
            [displayWindow.contentView addSubview:deckBars[i]];
        }
    }
    [displayWindow orderFront:nil];
    [self updateMonitors];
}
- (void)buildCue:(NSView *)v {
    label(v,@"Master and headphones",26,12,460,20);
    [self button:@"Audio MIDI Setup…" in:v x:411 y:5 w:187 action:@selector(setup:)];
    [self button:@"Refresh" in:v x:603 y:5 w:110 action:@selector(rescan:)];
    label(v,@"Output device",26,64,140,13);
    output=[self menu:v x:179 y:57 w:534 action:@selector(changeRoute:)];
    label(v,@"Routing",26,106,140,13);
    routeMode=[self menu:v x:179 y:99 w:534 action:@selector(changeRoute:)];
    [routeMode addItemsWithTitles:@[@"Stereo master only",@"DJ splitter · Left master / right headphones (mono)",@"Separate stereo pairs · Four or more outputs"]];
    label(v,@"Master pair",26,150,140,13);
    masterPair=[self menu:v x:179 y:143 w:147 action:NULL];
    label(v,@"Headphones pair",389,150,147,13);
    cuePair=[self menu:v x:555 y:143 w:158 action:NULL];
    [self button:@"Apply routing" in:v x:22 y:190 w:148 action:@selector(route:)];
    label(v,@"Lower levels first. Switching routing briefly interrupts playback.",184,198,520,12);
    status=label(v,@"",26,240,690,13);
    label(v,@"Listen before mixing",26,289,414,17);
    label(v,@"Headphone cue",26,331,150,13);
    for(int d=0;d<4;d++){
        cueChecks[d]=[NSButton checkboxWithTitle:[NSString stringWithFormat:@"Deck %d",d+1] target:self action:@selector(monitorCue:)];
        cueChecks[d].frame=NSMakeRect(181+d*131,327,118,24);
        cueChecks[d].tag=d;
        [v addSubview:cueChecks[d]];
    }
    label(v,@"Headphone level",26,376,146,13);
    label(v,@"Cue / master",26,420,140,13);
    for(int i=0;i<2;i++) {
        cueSliders[i]=[NSSlider sliderWithValue:0 minValue:0 maxValue:100 target:self action:@selector(cueValue:)];
        cueSliders[i].frame=NSMakeRect(180,373+44*i,401,24);
        cueSliders[i].tag=i;
        [v addSubview:cueSliders[i]];
        cueText[i]=label(v,@"",594,376+44*i,122,12);
    }
    label(v,@"Cue follows EQ before the faders. Recordings always use the stereo master.",26,467,690,12);
}
- (void)monitorCue:(NSButton *)button {dj_cue_toggle((int)button.tag);}
- (void)cueValue:(NSSlider *)slider {
    if(slider.tag) dj_cue_blend(slider.intValue);
    else dj_cue_level(slider.intValue);
    [self updateMonitors];
}
- (void)changeRoute:(id)sender {
    BOOL multi=routeMode.indexOfSelectedItem==2;
    int channels=MIN(64,channelsOn([devices[output.indexOfSelectedItem][1] unsignedIntValue],NO));
    [masterPair removeAllItems];[cuePair removeAllItems];
    for(int n=0;n<channels/2;n++) {
        NSString *pair=[NSString stringWithFormat:@"%d + %d",2*n+1,2*n+2];
        [masterPair addItemWithTitle:pair];[cuePair addItemWithTitle:pair];
    }
    if(channels>=4) [cuePair selectItemAtIndex:1];
    masterPair.enabled=cuePair.enabled=multi && channels>=4;
    if(sender) status.stringValue=multi && channels<4?@"Choose a multichannel interface or an Aggregate Device with at least four outputs.":@"Press Apply routing to use this selection.";
}
- (void)route:(id)sender {
    uint32_t device=[devices[output.indexOfSelectedItem][1] unsignedIntValue];
    int mode=(int)routeMode.indexOfSelectedItem;
    int master=(int)masterPair.indexOfSelectedItem,phones=(int)cuePair.indexOfSelectedItem;
    if(mode==2 && (master<0 || phones<0 || master==phones || !device)) {
        status.stringValue=@"Select a specific audio device and two different stereo pairs.";return;
    }
    if(mode==1 && channelsOn(device,NO)<2) {
        status.stringValue=@"Select an output with at least two channels.";return;
    }
    int result=dj_route_output(device,mode,master,phones);
    [self refresh];
    if (result!=1) status.stringValue=result<0?@"Stop recording before changing outputs.":
        dj_output_running()?@"Couldn’t open this route. The previous output is still active.":@"Output unavailable. Reconnect the interface, refresh, then apply routing.";
}
- (void)buildVinyl:(NSView *)v {
    label(v,@"Relative vinyl control",26,12,420,20);
    [self button:@"Refresh" in:v x:600 y:5 w:113 action:@selector(rescan:)];
    label(v,@"Connect a stereo timecode source through a phono preamp, mixer or interface.",26,55,685,13);
    label(v,@"Audio input",26,101,146,13);
    vinylInput=[self menu:v x:179 y:94 w:534 action:@selector(vinylSource:)];
    label(v,@"Stereo pair",148,150,135,12);
    label(v,@"Carrier",309,150,110,12);
    label(v,@"Direction",443,150,110,12);
    label(v,@"Live input",565,150,140,12);
    for(int d=0;d<4;d++) {
        int y=175+44*d;
        label(v,[NSString stringWithFormat:@"Deck %d",d+1],26,y+6,110,13);
        vinylPair[d]=[self menu:v x:142 y:y w:146 action:NULL];
        carrier[d]=[self menu:v x:304 y:y w:119 action:NULL];
        [carrier[d] addItemsWithTitles:@[@"1000 Hz",@"1200 Hz",@"2000 Hz"]];
        reverseInput[d]=[NSButton checkboxWithTitle:@"Invert" target:nil action:NULL];
        reverseInput[d].frame=NSMakeRect(443,y+3,109,22);
        [v addSubview:reverseInput[d]];
        signal[d]=label(v,@"Off",565,y+6,146,12);
    }
    [self button:@"Start / apply" in:v x:22 y:363 w:141 action:@selector(enableVinyl:)];
    [self button:@"Stop input" in:v x:171 y:363 w:129 action:@selector(disableVinyl:)];
    vinylInfo=label(v,@"Input starts only when you enable it.",26,414,690,13);
    label(v,@"Press Play on a loaded deck to follow the record. Invert if forward rotation plays backwards.",26,450,693,12);
    label(v,@"Stopping input restores internal playback. Needle position and absolute mode are unavailable.",26,473,693,12);
}
- (void)vinylSource:(id)sender {
    int count=MIN(8,channelsOn([recorders[vinylInput.indexOfSelectedItem][1] unsignedIntValue],YES)/2);
    for(int d=0;d<4;d++) {
        [vinylPair[d] removeAllItems];
        [vinylPair[d] addItemWithTitle:@"Off"];
        for(int i=0;i<count;i++) [vinylPair[d] addItemWithTitle:[NSString stringWithFormat:@"%d + %d",i*2+1,i*2+2]];
        vinylPair[d].enabled=count>0;
    }
}
- (void)enableVinyl:(id)sender {
    uint32_t device=[recorders[vinylInput.indexOfSelectedItem][1] unsignedIntValue];
    if(!device) {vinylInfo.stringValue=@"Choose a stereo audio input.";return;}
    BOOL any=NO;
    for(int d=0;d<4;d++) if(vinylPair[d].indexOfSelectedItem>0) any=YES;
    if(!any){vinylInfo.stringValue=@"Assign at least one deck to a stereo pair.";return;}
    AVAuthorizationStatus access=[AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if(access==AVAuthorizationStatusNotDetermined) {
        vinylInfo.stringValue=@"Allow microphone access for timecode, then click Start again.";
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted){}];
        return;
    }
    if(access!=AVAuthorizationStatusAuthorized) {
        vinylInfo.stringValue=@"Enable microphone access for Sanguine in Privacy & Security.";return;
    }
    int pairs[4],hz[4],sizes[]={1000,1200,2000};
    for(int i=0;i<4;i++) {
        pairs[i]=(int)vinylPair[i].indexOfSelectedItem-1;
        hz[i]=sizes[carrier[i].indexOfSelectedItem]*(reverseInput[i].state?-1:1);
    }
    vinylInfo.stringValue=dj_dvs_start(device,pairs,hz)?@"Input active. Look for +1.00× at normal speed.":@"Couldn’t start input. Check channels, drivers and permissions.";
}
- (void)disableVinyl:(id)sender {
    dj_dvs_start(0,NULL,NULL);
    vinylInfo.stringValue=@"Input stopped. Internal deck timing restored.";
    [self refresh];
}
- (void)updateMonitors {
    BOOL show=displayWindow.isVisible;
    if(!show && !panel.isVisible) return;
    int volume=dj_cue_get_level(),blend=dj_cue_get_blend();
    cueSliders[0].intValue=volume;cueSliders[1].intValue=blend;
    cueText[0].stringValue=[NSString stringWithFormat:@"%d%%",volume];
    cueText[1].stringValue=[NSString stringWithFormat:@"%d%% master",blend];
    for(int d=0;d<4;d++){
        cueChecks[d].state=dj_cue_enabled(d);
        uint32_t seq=dj_dvs_sequence(d);
        if(seq!=lastSeq[d]) same[d]=0;
        else if(same[d]<10) same[d]++;
        lastSeq[d]=seq;
        signal[d].stringValue=dj_dvs_source(d)<0?@"Off":same[d]>3?@"No input":
            [NSString stringWithFormat:@"%+.2f×   %d%%",dj_dvs_speed(d)*.0001,dj_dvs_level(d)];
        if(show) {
            uint8_t buf[256]={0};dj_deck_title(d,buf,sizeof buf);
            NSString *name=[NSString stringWithUTF8String:(char *)buf];
            deckTitles[d].stringValue=[NSString stringWithFormat:@"%d   %@",d+1,name.length?name:@"Empty deck"];
            float pos=dj_deck_pos_sec(d),dur=dj_deck_dur_sec(d);
            float speed=dj_dvs_source(d)>=0?(same[d]>3?0:.0001*dj_dvs_speed(d)):1+dj_deck_pitch(d);
            deckData[d].stringValue=[NSString stringWithFormat:@"%@    %05.1f BPM    %02d:%02d / %02d:%02d   %@  %@",
              dj_deck_is_playing(d)?@"PLAY":@"HOLD",dj_deck_bpm(d)*fabs(speed),(int)pos/60,(int)pos%60,
              (int)dur/60,(int)dur%60,dj_cue_enabled(d)?@"CUE":@"",dj_dvs_source(d)>=0?@"VINYL":@""];
            deckBars[d].doubleValue=dur>0?pos*100/dur:0;
        }
    }
}
