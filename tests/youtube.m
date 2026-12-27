#import <Foundation/Foundation.h>
#include <stdatomic.h>

// Exercise the search worker under real NSURLSession callbacks without network access.
static _Atomic int attempts;
static int scenario;
@interface SearchProtocol : NSURLProtocol
@end
@implementation SearchProtocol
+ (BOOL)canInitWithRequest:(NSURLRequest *)request {
    return [request.URL.host isEqual:@"www.youtube.com"];
}
+ (NSURLRequest *)canonicalRequestForRequest:(NSURLRequest *)request { return request; }
- (void)stopLoading {}
- (void)startLoading {
    int attempt = ++attempts;
    if (scenario == 1 || (scenario == 0 && attempt == 1)) {
        [self.client URLProtocol:self didFailWithError:[NSError errorWithDomain:NSURLErrorDomain
            code:NSURLErrorTimedOut userInfo:nil]];
        return;
    }
    NSString *body = @"{\"contents\":[{\"videoRenderer\":{\"videoId\":\"abcdefghijk\","
                      "\"title\":{\"runs\":[{\"text\":\"Jazz\"}]},\"lengthText\":{\"simpleText\":\"3:06\"}}}]}";
    if (scenario == 5) body = @"{\"title\":\"Sample\",\"author_name\":\"Test channel\"}";
    if (scenario == 2) body = @"{\"contents\":[]}";
    if (scenario == 3) body = @"<html>Unavailable</html>";
    NSHTTPURLResponse *response = [[NSHTTPURLResponse alloc] initWithURL:self.request.URL
        statusCode:scenario == 4 ? 429 : 200 HTTPVersion:nil headerFields:nil];
    [self.client URLProtocol:self didReceiveResponse:response cacheStoragePolicy:NSURLCacheStorageNotAllowed];
    [self.client URLProtocol:self didLoadData:[body dataUsingEncoding:NSUTF8StringEncoding]];
    [self.client URLProtocolDidFinishLoading:self];
}
@end

void mock_search(int mode) {
    if (mode == 0) [NSURLProtocol registerClass:SearchProtocol.class];
    scenario = mode;
    attempts = 0;
}
int search_attempts(void) { return attempts; }
