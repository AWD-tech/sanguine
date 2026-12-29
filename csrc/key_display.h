#pragma once
#import <Foundation/Foundation.h>

// Mirror workflow.blood for AppKit views. Files, sync and the engine keep
// Camelot identifiers so display changes never alter a track or a crate rule.
static NSString *const SGKeyFormatChanged=@"SanguineKeyFormatChanged";
static inline NSInteger sgKeyFormat(void) {
    return [NSUserDefaults.standardUserDefaults integerForKey:@"Sanguine.Workspace.3"];
}
static inline NSString *sgKeyLabel(NSString *key, NSInteger format) {
    if (!key.length) return @"—";
    if (!format) return key;
    NSInteger n=key.integerValue;
    BOOL major=[key hasSuffix:@"B"];
    if (n<1 || n>12 || (!major && ![key hasSuffix:@"A"])) return key;
    if (format==2) return [NSString stringWithFormat:@"%ld%@",1+(n+4)%12,major?@"d":@"m"];
    static NSString *const names[]={
        @"Abmin",@"Ebmin",@"Bbmin",@"Fmin",@"Cmin",@"Gmin",@"Dmin",@"Amin",@"Emin",@"Bmin",@"F#min",@"C#min",
        @"Bmaj",@"F#maj",@"Dbmaj",@"Abmaj",@"Ebmaj",@"Bbmaj",@"Fmaj",@"Cmaj",@"Gmaj",@"Dmaj",@"Amaj",@"Emaj"
    };
    return names[n-1+(major?12:0)];
}
static inline NSString *sgDisplayKey(NSString *key) {
    return sgKeyLabel(key,sgKeyFormat());
}
