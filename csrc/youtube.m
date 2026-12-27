#import <Foundation/Foundation.h>
#include "youtube.h"

static NSDictionary *dictionary(id value) {
    return [value isKindOfClass:NSDictionary.class] ? value : nil;
}

static NSString *string(id value) {
    return [value isKindOfClass:NSString.class] ? value : nil;
}

static NSString *label(id value) {
    NSDictionary *node = dictionary(value);
    if (string(node[@"simpleText"])) return node[@"simpleText"];
    if (![node[@"runs"] isKindOfClass:NSArray.class]) return nil;
    NSMutableString *text = [NSMutableString string];
    for (id run in node[@"runs"]) [text appendString:string(dictionary(run)[@"text"]) ?: @""];
    return text;
}

static void copyLabel(char *dst, size_t capacity, NSString *text) {
    NSUInteger n = 0;
    [text getBytes:dst maxLength:capacity-1 usedLength:&n encoding:NSUTF8StringEncoding
           options:0 range:NSMakeRange(0, text.length) remainingRange:NULL];
    dst[n] = 0;
}

static void collect(id node, YtEntry *items, int limit, int *count, NSMutableSet *seen) {
    if (*count >= limit) return;
    if ([node isKindOfClass:NSArray.class]) {
        for (id child in node) collect(child, items, limit, count, seen);
        return;
    }
    NSDictionary *obj = dictionary(node);
    if (!obj) return;
    NSDictionary *video = dictionary(obj[@"videoRenderer"]);
    if (!video) {
        for (id key in obj) collect(obj[key], items, limit, count, seen);
        return;
    }
    NSString *vid = string(video[@"videoId"]), *title = label(video[@"title"]);
    if (vid.length != 11 || [vid rangeOfString:@"[^A-Za-z0-9_-]" options:NSRegularExpressionSearch].location != NSNotFound ||
        !title.length || [seen containsObject:vid]) return;
    [seen addObject:vid];
    YtEntry *item = &items[(*count)++];
    copyLabel(item->id, sizeof item->id, vid);
    copyLabel(item->title, sizeof item->title, title);
    NSString *channel = label(video[@"ownerText"]);
    copyLabel(item->channel, sizeof item->channel, channel.length ? channel : @"YouTube");
    snprintf(item->url, sizeof item->url, "https://www.youtube.com/watch?v=%s", item->id);
    for (NSString *part in [label(video[@"lengthText"]) componentsSeparatedByString:@":"])
        item->duration_sec = item->duration_sec * 60 + part.intValue;
}

// Only the search worker waits. Abandon obsolete live queries even on a stalled connection.
static NSDictionary *requestMetadata(NSMutableURLRequest *request, uint64_t generation,
                                     int attempts, const char **status) {
    for (int i = 0; i < attempts && dj_yt_current(generation); ++i) {
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block NSData *body;
        __block NSInteger code, error;
        NSURLSessionDataTask *task = [NSURLSession.sharedSession dataTaskWithRequest:request
            completionHandler:^(NSData *data, NSURLResponse *response, NSError *failure) {
                body = data;
                code = [(NSHTTPURLResponse *)response statusCode];
                error = failure.code;
                dispatch_semaphore_signal(done);
            }];
        [task resume];
        int remaining = (int)(request.timeoutInterval * 4);
        while (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 4))) {
            if (!dj_yt_current(generation) || --remaining == 0) {
                [task cancel];
                break;
            }
        }
        if (!dj_yt_current(generation)) return nil;
        if (!remaining || error == NSURLErrorTimedOut) {
            *status = "YouTube timed out. Try again.";
        } else if (error == NSURLErrorNotConnectedToInternet) {
            *status = "Offline. Check your connection.";
            return nil;
        } else if (error) {
            *status = "Could not reach YouTube. Try again.";
        } else if (code == 429) {
            *status = "Too many searches. Try again later.";
            return nil;
        } else if (code != 200) {
            *status = "YouTube rejected the search.";
            if (code < 500 && code != 408) return nil;
        } else {
            NSDictionary *doc = body.length ? dictionary([NSJSONSerialization JSONObjectWithData:body options:0 error:nil]) : nil;
            if (!doc) *status = "YouTube sent an unexpected response.";
            return doc;
        }
    }
    return nil;
}

int dj_search_metadata(const char *query, uint64_t generation, YtEntry *items, int limit,
                       const char **status) {
    @autoreleasepool {
        NSString *q = @(query);
        if (!q.length || limit < 1) return 0;
        NSRegularExpression *link = [NSRegularExpression regularExpressionWithPattern:
            @"(?:[?&]v=|youtu\\.be/|shorts/|live/)([A-Za-z0-9_-]{11})(?![A-Za-z0-9_-])"
            options:0 error:nil];
        NSTextCheckingResult *match = [link firstMatchInString:q options:0 range:NSMakeRange(0, q.length)];
        if (match) {
            NSString *vid = [q substringWithRange:[match rangeAtIndex:1]];
            NSString *watch = [@"https://www.youtube.com/watch?v=" stringByAppendingString:vid];
            NSURLComponents *url = [NSURLComponents componentsWithString:@"https://www.youtube.com/oembed"];
            url.queryItems = @[[NSURLQueryItem queryItemWithName:@"format" value:@"json"],
                               [NSURLQueryItem queryItemWithName:@"url" value:watch]];
            NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:url.URL];
            request.timeoutInterval = 4;
            NSDictionary *meta = requestMetadata(request, generation, 1, status);
            copyLabel(items->id, sizeof items->id, vid);
            copyLabel(items->url, sizeof items->url, watch);
            copyLabel(items->title, sizeof items->title, string(meta[@"title"]) ?: [NSString stringWithFormat:@"YouTube Track (%@)", vid]);
            copyLabel(items->channel, sizeof items->channel, string(meta[@"author_name"]) ?: @"YouTube");
            items->duration_sec = 180;
            return 1;
        }
        NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:
            [NSURL URLWithString:@"https://www.youtube.com/youtubei/v1/search"]];
        request.HTTPMethod = @"POST";
        request.timeoutInterval = 10;
        [request setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
        request.HTTPBody = [NSJSONSerialization dataWithJSONObject:@{
            @"context": @{@"client": @{@"clientName": @"WEB", @"clientVersion": @"2.20241201.01.00"}},
            @"query": q
        } options:0 error:nil];
        NSDictionary *doc = requestMetadata(request, generation, 2, status);
        if (!doc) return 0;
        id contents = doc[@"contents"];
        if (!dictionary(contents) && ![contents isKindOfClass:NSArray.class]) {
            *status = "YouTube sent an unexpected response.";
            return 0;
        }
        int count = 0;
        collect(contents, items, limit, &count, [NSMutableSet set]);
        if (!count) *status = "No YouTube results. Try another search.";
        return count;
    }
}
