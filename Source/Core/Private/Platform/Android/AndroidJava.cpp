#include "Platform/Android/AndroidBridge.h"

#include "Platform/Android/AndroidProcess.h"
#include "Platform/Process.h"
#include "Platform/Text.h"

#include "Shalltear/Core/Log.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <string>

#include <android/asset_manager_jni.h>
#include <android/native_window_jni.h>
#include <jni.h>

// defined by each Android image (player library, test package)
extern "C" int ShalltearPlayerMain(int argc, char** argv);

namespace Shalltear::Android {

	namespace {

		constexpr const char* BRIDGE_CLASS = "dev/shalltear/player/PlayerBridge";

		JavaVM* _vm = nullptr;
		jclass _playerBridge = nullptr;
		jmethodID _finish = nullptr;
		jmethodID _gameExited = nullptr;
		jmethodID _refreshRate = nullptr;
		jmethodID _capturePointer = nullptr;
		jobject _assets = nullptr;

		JNIEnv* CurrentEnv() {
			JNIEnv* env = nullptr;
			return _vm && _vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK ? env : nullptr;
		}

		str ToUTF8(JNIEnv* env, jstring text) {
			if (!text) {
				return {};
			}
			const jsize length = env->GetStringLength(text);
			const jchar* units = env->GetStringChars(text, nullptr);
			std::wstring points;
			points.reserve(static_cast<size_t>(length));
			for (jsize at = 0; at < length; ++at) {
				char32_t unit = units[at];
				if (unit >= 0xD800 && unit < 0xDC00 && at + 1 < length && units[at + 1] >= 0xDC00 && units[at + 1] < 0xE000) {
					unit = 0x10000 + ((unit - 0xD800) << 10) + (units[at + 1] - 0xDC00);
					++at;
				}
				points.push_back(static_cast<wchar_t>(unit));
			}
			env->ReleaseStringChars(text, units);
			return Platform::WideToUTF8(points);
		}

		template <typename TCall>
		void WithActivity(TCall&& call) {
			void* activity = GetBridge().GetActivity();
			if (!_vm || !activity) {
				return;
			}
			JNIEnv* env = CurrentEnv();
			const bool attached = !env && _vm->AttachCurrentThread(&env, nullptr) == JNI_OK;
			if (!env) {
				return;
			}
			call(env, static_cast<jobject>(activity));
			if (env->ExceptionCheck()) {
				env->ExceptionDescribe();
				env->ExceptionClear();
			}
			if (attached) {
				_vm->DetachCurrentThread();
			}
		}

		void CallWithActivity(jmethodID method, jint value, bool withValue) {
			WithActivity([&](JNIEnv* env, jobject activity) {
				if (withValue) {
					env->CallStaticVoidMethod(_playerBridge, method, activity, value);
				} else {
					env->CallStaticVoidMethod(_playerBridge, method, activity);
				}
			});
		}

		f32 RefreshRate() {
			f32 rate = 0.0f;
			WithActivity([&](JNIEnv* env, jobject activity) {
				rate = static_cast<f32>(env->CallStaticFloatMethod(_playerBridge, _refreshRate, activity));
			});
			return rate;
		}

		void CapturePointer(bool captured) {
			WithActivity([&](JNIEnv* env, jobject activity) {
				env->CallStaticVoidMethod(_playerBridge, _capturePointer, activity, captured ? JNI_TRUE : JNI_FALSE);
			});
		}

		void AttachThread() {
			JNIEnv* env = nullptr;
			JavaVMAttachArgs arguments{JNI_VERSION_1_6, "ShalltearGame", nullptr};
			_vm->AttachCurrentThread(&env, &arguments);
		}

		void GameExited(int code) {
			CallWithActivity(_gameExited, static_cast<jint>(code), true);
			_vm->DetachCurrentThread();
		}

		void FinishActivity() {
			CallWithActivity(_finish, 0, false);
		}

		void ReleaseReference(void* globalReference) {
			if (JNIEnv* env = CurrentEnv()) {
				env->DeleteGlobalRef(static_cast<jobject>(globalReference));
			}
		}

		void Post(RecordKind kind, jint value = 0, jint width = 0, jint height = 0, void* pointer = nullptr) {
			Record record;
			record.kind = kind;
			record.value = value;
			record.width = width;
			record.height = height;
			record.pointer = pointer;
			GetBridge().GetQueue().Post(record);
		}

		void JNICALL NativeStart(JNIEnv* env, jclass, jobject activity, jobject assets, jstring files, jobjectArray arguments) {
			if (!_assets && assets) {
				_assets = env->NewGlobalRef(assets);
				SetAssetManager(AAssetManager_fromJava(env, _assets));
			}
			StartInfo info;
			info.activity = env->NewGlobalRef(activity);
			if (!GetBridge().HasGameStarted()) {
				Platform::SetUserDataDirectory(ToUTF8(env, files));
				info.arguments.push_back("ShalltearPlayer");
				const jsize count = arguments ? env->GetArrayLength(arguments) : 0;
				for (jsize at = 0; at < count; ++at) {
					jstring argument = static_cast<jstring>(env->GetObjectArrayElement(arguments, at));
					info.arguments.push_back(ToUTF8(env, argument));
					env->DeleteLocalRef(argument);
				}
			}
			GetBridge().Start(std::move(info), &ShalltearPlayerMain);
		}

		void JNICALL NativeLifecycle(JNIEnv*, jclass, jint kind, jint value) {
			Post(static_cast<RecordKind>(kind), value);
		}

		void JNICALL NativeSurfaceCreated(JNIEnv* env, jclass, jobject surface) {
			Post(RecordKind::SurfaceCreated, 0, 0, 0, ANativeWindow_fromSurface(env, surface));
		}

		void JNICALL NativeSurfaceChanged(JNIEnv* env, jclass, jobject surface, jint format, jint width, jint height) {
			Post(RecordKind::SurfaceChanged, format, width, height, ANativeWindow_fromSurface(env, surface));
		}

		void JNICALL NativeSurfaceDestroyed(JNIEnv*, jclass) {
			Record record;
			record.kind = RecordKind::SurfaceDestroyed;
			GetBridge().GetQueue().PostAndWait(record);
		}

		void JNICALL NativeTouch(JNIEnv*, jclass, jint action, jint pointer, jfloat x, jfloat y, jfloat pressure) {
			Record record;
			record.kind = RecordKind::Touch;
			record.input.action = action;
			record.input.code = pointer;
			record.input.axes[0] = x;
			record.input.axes[1] = y;
			record.input.axes[2] = pressure;
			GetBridge().GetQueue().Post(record);
		}

		void JNICALL NativeKey(JNIEnv*, jclass, jboolean down, jint keyCode, jint scanCode, jint metaState, jint repeat, jint character) {
			Record record;
			record.kind = RecordKind::Key;
			record.input.down = down != JNI_FALSE;
			record.input.code = keyCode;
			record.input.scanCode = scanCode;
			record.input.metaState = metaState;
			record.input.repeat = repeat;
			record.input.character = character;
			GetBridge().GetQueue().Post(record);
		}

		void JNICALL NativeMouse(JNIEnv*, jclass, jint action, jint button, jfloat x, jfloat y, jfloat horizontal, jfloat vertical) {
			Record record;
			record.kind = RecordKind::Mouse;
			record.input.action = action;
			record.input.code = button;
			record.input.axes[0] = x;
			record.input.axes[1] = y;
			record.input.axes[2] = horizontal;
			record.input.axes[3] = vertical;
			GetBridge().GetQueue().Post(record);
		}

		void JNICALL NativeGamepadDevice(JNIEnv*, jclass, jint device, jboolean connected) {
			Record record;
			record.kind = connected != JNI_FALSE ? RecordKind::GamepadAdded : RecordKind::GamepadRemoved;
			record.input.device = device;
			GetBridge().GetQueue().Post(record);
		}

		void JNICALL NativeGamepadKey(JNIEnv*, jclass, jint device, jint keyCode, jboolean down) {
			Record record;
			record.kind = RecordKind::GamepadKey;
			record.input.device = device;
			record.input.code = keyCode;
			record.input.down = down != JNI_FALSE;
			GetBridge().GetQueue().Post(record);
		}

		void JNICALL NativeGamepadAxes(JNIEnv*, jclass, jint device, jfloat leftX, jfloat leftY, jfloat rightX, jfloat rightY, jfloat leftTrigger,
									   jfloat rightTrigger, jfloat hatX, jfloat hatY) {
			Record record;
			record.kind = RecordKind::GamepadAxes;
			record.input.device = device;
			const jfloat axes[] = {leftX, leftY, rightX, rightY, leftTrigger, rightTrigger, hatX, hatY};
			std::copy(std::begin(axes), std::end(axes), record.input.axes);
			GetBridge().GetQueue().Post(record);
		}

		jint Refuse(JNIEnv* env, const str& message) {
			if (env->ExceptionCheck()) {
				env->ExceptionDescribe();
				env->ExceptionClear();
			}
			Platform::WriteSystemLog(LogLevel::Fatal, "[Android] " + message);
			return JNI_ERR;
		}

	} // anonymous namespace

} // namespace Shalltear::Android

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
	using namespace Shalltear::Android;
	JNIEnv* env = nullptr;
	if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
		return JNI_ERR;
	}
	jclass local = env->FindClass(BRIDGE_CLASS);
	if (!local) {
		return Refuse(env, std::format("{} wasn't found. Package the engine's classes.dex", BRIDGE_CLASS));
	}
	_playerBridge = static_cast<jclass>(env->NewGlobalRef(local));
	env->DeleteLocalRef(local);
	const JNINativeMethod natives[] = {
		{"nativeStart", "(Landroid/app/Activity;Landroid/content/res/AssetManager;Ljava/lang/String;[Ljava/lang/String;)V",
		 reinterpret_cast<void*>(&NativeStart)},
		{"nativeLifecycle", "(II)V", reinterpret_cast<void*>(&NativeLifecycle)},
		{"nativeSurfaceCreated", "(Landroid/view/Surface;)V", reinterpret_cast<void*>(&NativeSurfaceCreated)},
		{"nativeSurfaceChanged", "(Landroid/view/Surface;III)V", reinterpret_cast<void*>(&NativeSurfaceChanged)},
		{"nativeSurfaceDestroyed", "()V", reinterpret_cast<void*>(&NativeSurfaceDestroyed)},
		{"nativeTouch", "(IIFFF)V", reinterpret_cast<void*>(&NativeTouch)},
		{"nativeKey", "(ZIIIII)V", reinterpret_cast<void*>(&NativeKey)},
		{"nativeMouse", "(IIFFFF)V", reinterpret_cast<void*>(&NativeMouse)},
		{"nativeGamepadDevice", "(IZ)V", reinterpret_cast<void*>(&NativeGamepadDevice)},
		{"nativeGamepadKey", "(IIZ)V", reinterpret_cast<void*>(&NativeGamepadKey)},
		{"nativeGamepadAxes", "(IFFFFFFFF)V", reinterpret_cast<void*>(&NativeGamepadAxes)},
	};
	if (env->RegisterNatives(_playerBridge, natives, static_cast<jint>(std::size(natives))) != JNI_OK) {
		return Refuse(env, std::format("{} lacks a native method of this engine. Package this engine's classes.dex", BRIDGE_CLASS));
	}
	_finish = env->GetStaticMethodID(_playerBridge, "finish", "(Landroid/app/Activity;)V");
	_gameExited = env->GetStaticMethodID(_playerBridge, "onGameExited", "(Landroid/app/Activity;I)V");
	_refreshRate = env->GetStaticMethodID(_playerBridge, "refreshRate", "(Landroid/app/Activity;)F");
	_capturePointer = env->GetStaticMethodID(_playerBridge, "capturePointer", "(Landroid/app/Activity;Z)V");
	if (!_finish || !_gameExited || !_refreshRate ||
		!_capturePointer) {
		return Refuse(env, std::format("{} lacks a method this engine calls. Package this engine's classes.dex", BRIDGE_CLASS));
	}
	_vm = vm;
	SetVM(vm);
	JavaHooks hooks;
	hooks.attachThread = &AttachThread;
	hooks.gameExited = &GameExited;
	hooks.finishActivity = &FinishActivity;
	hooks.releaseReference = &ReleaseReference;
	hooks.refreshRate = &RefreshRate;
	hooks.capturePointer = &CapturePointer;
	GetBridge().SetHooks(hooks);
	return JNI_VERSION_1_6;
}
