#include "HTTPBackend.h"

#include "Platform/Android/AndroidNetworkJava.h"

#include <vector>

namespace Shalltear::Net::HTTPBackend {

	namespace {

		constexpr jsize CHUNK_BYTES = 64 * 1024;

		void Fail(HTTP::Response& response, Control& control, const str& error, bool timedOut) {
			if (control.cancelled) {
				response.result = control.timedOut ? HTTP::Result::TimedOut : HTTP::Result::Cancelled;
				response.error = control.timedOut ? "timed out" : "cancelled";
			} else if (timedOut) {
				response.result = HTTP::Result::TimedOut;
				response.error = "timed out";
			} else {
				response.result = HTTP::Result::Failed;
				response.error = error;
			}
		}

	} // anonymous namespace

	bool IsAvailable() {
		AndroidJava::ScopedEnv env;
		return AndroidJava::GetMethods(env.Get()) != nullptr;
	}

	void Perform(const HTTP::Request& request, HTTP::Response& response, Control& control) {
		AndroidJava::ScopedEnv scoped;
		JNIEnv* env = scoped.Get();
		const AndroidJava::Methods* java = AndroidJava::GetMethods(env);
		if (!java) {
			response.error = "no HTTP backend on this system";
			return;
		}
		jobject local = env->CallStaticObjectMethod(java->bridge, java->newTransfer);
		jobject transfer = local ? env->NewGlobalRef(local) : nullptr;
		env->DeleteLocalRef(local);
		if (!transfer) {
			response.error = "couldn't start transfer: " + AndroidJava::TakeException(env);
			return;
		}
		{
			const std::scoped_lock guard(control.abortLock);
			control.abort = [java, transfer] {
				AndroidJava::ScopedEnv aborting;
				if (JNIEnv* abortEnv = aborting.Get()) {
					abortEnv->CallStaticVoidMethod(java->bridge, java->abort, transfer);
					abortEnv->ExceptionClear();
				}
			};
		}

		jstring url = AndroidJava::ToJava(env, request.url);
		jstring method = AndroidJava::ToJava(env, HTTP::GetMethodName(request.method));
		jobjectArray headers = env->NewObjectArray(static_cast<jsize>(request.headers.size() * 2), java->string, nullptr);
		for (size_t at = 0; at < request.headers.size(); ++at) {
			jstring name = AndroidJava::ToJava(env, request.headers[at].name);
			jstring value = AndroidJava::ToJava(env, request.headers[at].value);
			env->SetObjectArrayElement(headers, static_cast<jsize>(at * 2), name);
			env->SetObjectArrayElement(headers, static_cast<jsize>(at * 2 + 1), value);
			env->DeleteLocalRef(name);
			env->DeleteLocalRef(value);
		}
		const bool sendsBody = !request.body.empty() || request.method == HTTP::Method::Post || request.method == HTTP::Method::Put ||
							   request.method == HTTP::Method::Patch;
		jbyteArray body = sendsBody ? AndroidJava::ToJava(env, std::span<const u8>(request.body.data(), request.body.size())) : nullptr;
		const jint timeout = request.timeoutSeconds > 0.0f ? static_cast<jint>(request.timeoutSeconds * 1000.0f) : 0;
		if (control.cancelled) {
			env->CallStaticVoidMethod(java->bridge, java->abort, transfer);
		}
		env->CallStaticVoidMethod(java->bridge, java->open, transfer, url, method, headers, body, timeout,
								  static_cast<jint>(request.maxRedirects));
		env->DeleteLocalRef(url);
		env->DeleteLocalRef(method);
		env->DeleteLocalRef(headers);
		env->DeleteLocalRef(body);

		bool timedOut = false;
		str error = AndroidJava::TakeException(env, &timedOut);
		if (error.empty()) {
			response.status = static_cast<u32>(env->CallStaticIntMethod(java->bridge, java->status, transfer));
			error = AndroidJava::TakeException(env, &timedOut);
		}
		if (error.empty()) {
			auto* pairs = static_cast<jobjectArray>(env->CallStaticObjectMethod(java->bridge, java->headers, transfer));
			const jsize count = pairs ? env->GetArrayLength(pairs) : 0;
			for (jsize at = 0; at + 1 < count; at += 2) {
				auto* name = static_cast<jstring>(env->GetObjectArrayElement(pairs, at));
				auto* value = static_cast<jstring>(env->GetObjectArrayElement(pairs, at + 1));
				response.headers.push_back({AndroidJava::FromJava(env, name), AndroidJava::FromJava(env, value)});
				env->DeleteLocalRef(name);
				env->DeleteLocalRef(value);
			}
			env->DeleteLocalRef(pairs);
			auto* address = static_cast<jstring>(env->CallStaticObjectMethod(java->bridge, java->finalAddress, transfer));
			response.url = AndroidJava::FromJava(env, address);
			env->DeleteLocalRef(address);
			error = AndroidJava::TakeException(env, &timedOut);
		}

		bool writeFailed = false;
		if (error.empty() && request.method != HTTP::Method::Head) {
			const jlong length = env->CallStaticLongMethod(java->bridge, java->contentLength, transfer);
			const u64 total = length > 0 ? static_cast<u64>(length) : 0;
			jbyteArray buffer = env->NewByteArray(CHUNK_BYTES);
			std::vector<u8> chunk(CHUNK_BYTES);
			u64 received = 0;
			for (;;) {
				const jint read = env->CallStaticIntMethod(java->bridge, java->read, transfer, buffer);
				error = AndroidJava::TakeException(env, &timedOut);
				if (!error.empty() || read < 0) {
					break;
				}
				env->GetByteArrayRegion(buffer, 0, read, reinterpret_cast<jbyte*>(chunk.data()));
				if (read > 0 && !control.write(std::span<const u8>(chunk.data(), static_cast<size_t>(read)))) {
					writeFailed = true;
					break;
				}
				received += static_cast<u64>(read);
				if (control.progress && received > 0) {
					control.progress(received, total);
				}
			}
			env->DeleteLocalRef(buffer);
		}

		{
			const std::scoped_lock guard(control.abortLock);
			control.abort = nullptr;
		}
		env->CallStaticVoidMethod(java->bridge, java->close, transfer);
		env->ExceptionClear();
		env->DeleteGlobalRef(transfer);

		if (writeFailed) {
			response.result = HTTP::Result::Failed;
			response.error = "can't write response body";
		} else if (!error.empty() || control.cancelled) {
			Fail(response, control, error, timedOut);
		} else {
			response.result = HTTP::Result::Ok;
		}
	}

	bool SupportsAsync() {
		return false;
	}

	void StartAsync(const HTTP::Request&, std::shared_ptr<Control>, std::function<void(HTTP::Response)>) {
	}

} // namespace Shalltear::Net::HTTPBackend
