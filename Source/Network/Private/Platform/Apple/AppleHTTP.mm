#include "HTTPBackend.h"

#import <Foundation/Foundation.h>

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>

namespace Shalltear::Net::HTTPBackend {

	namespace {

		struct TransferState {
			HTTP::Response* response = nullptr;
			Control* control = nullptr;
			u32 maxRedirects = 0;
			u32 redirectCount = 0;
			u64 bytesReceived = 0;
			u64 expectedTotal = 0;
			bool writeFailed = false;
			bool tooManyRedirects = false;

			std::mutex mutex;
			std::condition_variable cv;
			bool done = false;
			NSError* completionError = nil;
		};

	} // anonymous namespace

} // namespace Shalltear::Net::HTTPBackend

@interface ShalltearHTTPDelegate : NSObject <NSURLSessionDataDelegate, NSURLSessionTaskDelegate> {
@public
	std::shared_ptr<Shalltear::Net::HTTPBackend::TransferState> _state;
}
@end

@implementation ShalltearHTTPDelegate

- (void)URLSession:(NSURLSession*)session
						  task:(NSURLSessionTask*)task
	willPerformHTTPRedirection:(NSHTTPURLResponse*)response
					newRequest:(NSURLRequest*)request
			 completionHandler:(void (^)(NSURLRequest*))completionHandler {
	(void)session;
	(void)response;
	std::shared_ptr<Shalltear::Net::HTTPBackend::TransferState> state = _state;
	if (!state) {
		completionHandler(nil);
		return;
	}
	if (state->control->cancelled) {
		[task cancel];
		completionHandler(nil);
		return;
	}
	NSString* scheme = request.URL.scheme.lowercaseString;
	if (![scheme isEqualToString:@"http"] && ![scheme isEqualToString:@"https"]) {
		completionHandler(nil);
		return;
	}
	if (state->maxRedirects == 0) {
		completionHandler(nil);
		return;
	}
	if (state->redirectCount >= state->maxRedirects) {
		state->tooManyRedirects = true;
		[task cancel];
		completionHandler(nil);
		return;
	}
	++state->redirectCount;
	completionHandler(request);
}

- (void)URLSession:(NSURLSession*)session
			  dataTask:(NSURLSessionDataTask*)dataTask
	didReceiveResponse:(NSURLResponse*)response
	 completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
	(void)session;
	std::shared_ptr<Shalltear::Net::HTTPBackend::TransferState> state = _state;
	if (!state || state->control->cancelled) {
		[dataTask cancel];
		completionHandler(NSURLSessionResponseCancel);
		return;
	}
	if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
		NSHTTPURLResponse* http = static_cast<NSHTTPURLResponse*>(response);
		state->response->status = static_cast<Shalltear::u32>(http.statusCode);
		if (http.URL && http.URL.absoluteString) {
			state->response->url = http.URL.absoluteString.UTF8String;
		}
		state->response->headers.clear();
		NSDictionary* fields = http.allHeaderFields;
		for (id rawKey in fields) {
			id rawValue = fields[rawKey];
			NSString* keyStr = [rawKey description];
			NSString* valStr = [rawValue description];
			if (keyStr && valStr) {
				state->response->headers.push_back({Shalltear::str(keyStr.UTF8String), Shalltear::str(valStr.UTF8String)});
			}
		}
	}
	const int64_t expected = response.expectedContentLength;
	state->expectedTotal = expected > 0 ? static_cast<Shalltear::u64>(expected) : 0;
	completionHandler(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession*)session dataTask:(NSURLSessionDataTask*)dataTask didReceiveData:(NSData*)data {
	(void)session;
	std::shared_ptr<Shalltear::Net::HTTPBackend::TransferState> state = _state;
	if (!state) {
		return;
	}
	if (state->control->cancelled) {
		[dataTask cancel];
		return;
	}
	const Shalltear::u8* bytes = static_cast<const Shalltear::u8*>(data.bytes);
	const size_t length = static_cast<size_t>(data.length);
	if (length > 0 && !state->control->write({bytes, length})) {
		state->writeFailed = true;
		[dataTask cancel];
		return;
	}
	state->bytesReceived += length;
	if (state->control->progress && state->bytesReceived > 0) {
		state->control->progress(state->bytesReceived, state->expectedTotal);
	}
}

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didCompleteWithError:(NSError*)error {
	(void)session;
	std::shared_ptr<Shalltear::Net::HTTPBackend::TransferState> state = _state;
	if (!state) {
		return;
	}
	if (task.response && [task.response isKindOfClass:[NSHTTPURLResponse class]] && state->response->status == 0) {
		NSHTTPURLResponse* http = static_cast<NSHTTPURLResponse*>(task.response);
		state->response->status = static_cast<Shalltear::u32>(http.statusCode);
		if (http.URL && http.URL.absoluteString) {
			state->response->url = http.URL.absoluteString.UTF8String;
		}
	}
	{
		std::lock_guard lock(state->mutex);
		state->completionError = error;
		state->done = true;
	}
	state->cv.notify_one();
}

@end

namespace Shalltear::Net::HTTPBackend {

	bool IsAvailable() {
		return true;
	}

	void Perform(const HTTP::Request& request, HTTP::Response& response, Control& control) {
		@autoreleasepool {
			NSString* urlString = [[NSString alloc] initWithBytes:request.url.data()
														   length:request.url.size()
														 encoding:NSUTF8StringEncoding];
			NSURL* url = urlString ? [NSURL URLWithString:urlString] : nil;
			NSString* scheme = url.scheme.lowercaseString;
			if (!url || (![scheme isEqualToString:@"http"] && ![scheme isEqualToString:@"https"])) {
				response.result = HTTP::Result::Failed;
				response.error = "invalid HTTP URL";
				return;
			}

			NSMutableURLRequest* urlRequest = [NSMutableURLRequest requestWithURL:url];
			const str method(HTTP::GetMethodName(request.method));
			urlRequest.HTTPMethod = [NSString stringWithUTF8String:method.c_str()];
			urlRequest.cachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
			if (request.timeoutSeconds > 0.0f) {
				urlRequest.timeoutInterval = static_cast<NSTimeInterval>(request.timeoutSeconds);
			}

			bool hasUserAgent = false;
			for (const HTTP::Header& header : request.headers) {
				NSString* name = [[NSString alloc] initWithBytes:header.name.data()
														  length:header.name.size()
														encoding:NSUTF8StringEncoding];
				NSString* value = [[NSString alloc] initWithBytes:header.value.data()
														   length:header.value.size()
														 encoding:NSUTF8StringEncoding];
				if (name && value) {
					if ([name caseInsensitiveCompare:@"User-Agent"] == NSOrderedSame) {
						hasUserAgent = true;
					}
					[urlRequest addValue:value forHTTPHeaderField:name];
				}
			}
			if (!hasUserAgent) {
				[urlRequest setValue:@"Shalltear" forHTTPHeaderField:@"User-Agent"];
			}

			if (!request.body.empty()) {
				urlRequest.HTTPBody = [NSData dataWithBytes:request.body.data() length:request.body.size()];
			} else if (request.method == HTTP::Method::Post || request.method == HTTP::Method::Put ||
					   request.method == HTTP::Method::Patch) {
				urlRequest.HTTPBody = [NSData data];
			}

			auto state = std::make_shared<TransferState>();
			state->response = &response;
			state->control = &control;
			state->maxRedirects = request.maxRedirects;

			ShalltearHTTPDelegate* delegate = [[ShalltearHTTPDelegate alloc] init];
			delegate->_state = state;

			NSURLSessionConfiguration* config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
			config.URLCache = nil;
			config.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
			config.HTTPShouldSetCookies = NO;
			if (request.timeoutSeconds > 0.0f) {
				config.timeoutIntervalForRequest = static_cast<NSTimeInterval>(request.timeoutSeconds);
				config.timeoutIntervalForResource = static_cast<NSTimeInterval>(request.timeoutSeconds);
			}

			NSOperationQueue* queue = [[NSOperationQueue alloc] init];
			queue.maxConcurrentOperationCount = 1;
			NSURLSession* session = [NSURLSession sessionWithConfiguration:config delegate:delegate delegateQueue:queue];
			NSURLSessionDataTask* task = [session dataTaskWithRequest:urlRequest];

			{
				std::lock_guard lock(control.abortLock);
				if (control.cancelled) {
					[session invalidateAndCancel];
					[queue waitUntilAllOperationsAreFinished];
					delegate->_state.reset();
					response.result = control.timedOut ? HTTP::Result::TimedOut : HTTP::Result::Cancelled;
					response.error = control.timedOut ? "timed out" : "cancelled";
					return;
				}
				control.abort = [task]() {
					[task cancel];
				};
			}

			[task resume];

			{
				std::unique_lock lock(state->mutex);
				state->cv.wait(lock, [&state]() {
					return state->done;
				});
			}

			{
				std::lock_guard lock(control.abortLock);
				control.abort = nullptr;
			}

			[session finishTasksAndInvalidate];
			[queue waitUntilAllOperationsAreFinished];
			delegate->_state.reset();

			NSError* error = state->completionError;
			if (!error) {
				response.result = HTTP::Result::Ok;
			} else if (state->writeFailed) {
				response.result = HTTP::Result::Failed;
				response.error = "can't write response body";
			} else if (state->tooManyRedirects) {
				response.result = HTTP::Result::Failed;
				response.error = "too many redirects";
			} else if (control.cancelled) {
				response.result = control.timedOut ? HTTP::Result::TimedOut : HTTP::Result::Cancelled;
				response.error = control.timedOut ? "timed out" : "cancelled";
			} else if (error.code == NSURLErrorTimedOut) {
				response.result = HTTP::Result::TimedOut;
				response.error = "timed out";
			} else {
				response.result = HTTP::Result::Failed;
				const char* desc = error.localizedDescription ? error.localizedDescription.UTF8String : "request failed";
				response.error = std::format("{} ({})", desc, static_cast<long>(error.code));
			}
		}
	}

	void Shutdown() {
	}

} // namespace Shalltear::Net::HTTPBackend
