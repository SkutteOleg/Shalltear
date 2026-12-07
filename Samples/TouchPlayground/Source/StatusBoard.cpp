#include "StatusBoard.h"

#if defined(__ANDROID__)
#include <jni.h>
#endif

SLT_REGISTER_TYPE(StatusBoard)

void StatusBoard::OnEnable() {
	Show("device", DescribeDevice());
	Show("battery", ReadBattery());
	Show("system", DescribeSystem());
	Show("wireframe", DescribeWireframe());
	_frameMs = 0.0f;
	_sinceShown = 0.0f;
	if (!Net::HTTP::IsAvailable()) {
		_network = "HTTPS: not in this build";
		Show("network", _network);
		return;
	}
	_network = "HTTPS: asking " + url;
	Show("network", _network);
	// answer delivered on a later frame, on this thread
	Handle<StatusBoard> self(this);
	const u64 start = Time::GetTicks();
	Net::HTTP::Request request;
	request.url = url;
	request.timeoutSeconds = 15.0f;
	_request = Net::HTTP::Send(std::move(request), [self, start](const Net::HTTP::Response &response) {
		StatusBoard *board = self.Get();
		if (!board) {
			return;
		}
		board->_request = 0;
		const f64 milliseconds = static_cast<f64>(Time::GetTicks() - start) * 1000.0 / static_cast<f64>(Time::GetTicksPerSecond());
		board->_network = response.result == Net::HTTP::Result::Ok
							  ? std::format("HTTPS: {} from {} in {:.0f} ms", response.status, response.url, milliseconds)
							  : std::format("HTTPS: no answer ({})", response.error);
		board->Show("network", board->_network);
	});
}

void StatusBoard::OnDisable() {
	if (_request != 0) {
		Net::HTTP::Cancel(_request);
		_request = 0;
	}
}

void StatusBoard::OnUpdate() {
	// smoothed (raw frame time too jumpy to read)
	const f32 milliseconds = Time::GetUnscaledDeltaTime() * 1000.0f;
	_frameMs = _frameMs == 0.0f ? milliseconds : _frameMs + (milliseconds - _frameMs) * 0.1f;
	_sinceShown += Time::GetUnscaledDeltaTime();
	if (_sinceShown >= 0.25f) {
		_sinceShown = 0.0f;
		Show("frame", std::format("frame: {:.1f} ms ({:.0f} per second)", _frameMs, _frameMs > 0.0f ? 1000.0f / _frameMs : 0.0f));
	}
}

void StatusBoard::Show(std::string_view id, std::string_view text) {
	UIPanelRenderer *panel = GetOwner()->GetComponent<UIPanelRenderer>().Get();
	if (UI::Context *context = panel ? panel->GetContext() : nullptr) {
		context->SetTextString(panel->FindElement(id), text);
	}
}

str StatusBoard::DescribeDevice() {
	// report's 1st line has GPU + its Vulkan version
	const str report = RenderSystem::BuildDeviceReport();
	const size_t end = report.find('\n');
	return "GPU: " + report.substr(0, end);
}

str StatusBoard::DescribeSystem() {
#if defined(SLT_PLATFORM_WEB)
	const char *system = "a browser";
#elif defined(SLT_PLATFORM_ANDROID)
	const char *system = "Android";
#elif defined(SLT_PLATFORM_LINUX)
	const char *system = "Linux";
#else
	const char *system = "Windows";
#endif
#if defined(SLT_CPU_WASM32)
	const char *cpu = "wasm32";
#elif defined(SLT_CPU_ARM64)
	const char *cpu = "arm64";
#else
	const char *cpu = "x64";
#endif
	const Window *window = WindowSystem::GetPrimaryWindow().Get();
	const bool canvas = window && window->GetNativeHandle().system == NativeWindowSystem::Web;
	return std::format("system: {} on {}, drawn into {}", system, cpu, canvas ? "a canvas" : "a window");
}

str StatusBoard::DescribeWireframe() {
	const RHI::Device *device = RenderSystem::GetDevice();
	return device && device->SupportsFillMode(RHI::FillMode::Wireframe) ? "wireframe: drawn on this device" : "wireframe: not on this device";
}

str StatusBoard::ReadBattery() {
#if defined(__ANDROID__)
	const NativeApplicationHandle handle = Application::GetNativeHandle();
	JavaVM *vm = static_cast<JavaVM *>(handle.javaVM);
	JNIEnv *env = nullptr;
	if (!vm || vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK) {
		return "battery: no Java VM";
	}
	// game classes loaded through app's class loader (not FindClass)
	jobject loader = static_cast<jobject>(handle.classLoader);
	jclass loaderClass = env->GetObjectClass(loader);
	jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
	jstring name = env->NewStringUTF("dev.shalltear.touchplayground.Battery");
	jclass battery = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, name));
	env->DeleteLocalRef(name);
	env->DeleteLocalRef(loaderClass);
	if (env->ExceptionCheck() || !battery) {
		// Battery.java is in Android/src (compiled by Gradle builds only)
		env->ExceptionClear();
		return "battery: build the PhoneLibraries profile (Gradle) to read it";
	}
	jmethodID level = env->GetStaticMethodID(battery, "level", "(Landroid/app/Activity;)I");
	const jint percent = level ? env->CallStaticIntMethod(battery, level, static_cast<jobject>(handle.activity)) : -1;
	if (env->ExceptionCheck()) {
		env->ExceptionClear();
	}
	env->DeleteLocalRef(battery);
	return percent < 0 ? str("battery: unknown") : std::format("battery: {}%", percent);
#else
	return "battery: read on a phone";
#endif
}
