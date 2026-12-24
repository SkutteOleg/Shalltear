#include "Platform/Android/AndroidBridge.h"

#include "Platform/Android/AndroidInput.h"
#include "Platform/Android/AndroidProcess.h"
#include "Platform/Process.h"
#include "Platform/Text.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"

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
		jmethodID _setClipboardText = nullptr;
		jmethodID _clipboardText = nullptr;
		jmethodID _capturePointer = nullptr;
		jmethodID _textBegin = nullptr;
		jmethodID _textSetState = nullptr;
		jmethodID _textEnd = nullptr;
		jmethodID _orientation = nullptr;
		jmethodID _setOrientation = nullptr;
		jmethodID _setKeepAwake = nullptr;
		jmethodID _hasVibrator = nullptr;
		jmethodID _vibrate = nullptr;
		jmethodID _cancelVibration = nullptr;
		jmethodID _permissionStatus = nullptr;
		jmethodID _requestPermission = nullptr;
		jmethodID _openURL = nullptr;
		jmethodID _showErrorDialog = nullptr;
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
			str utf8 = UTF16ToUTF8(std::u16string_view(reinterpret_cast<const char16_t*>(units), static_cast<size_t>(length)));
			env->ReleaseStringChars(text, units);
			return utf8;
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

		jstring ToJavaString(JNIEnv* env, std::string_view utf8) {
			const std::u16string units = UTF8ToUTF16(utf8);
			return env->NewString(reinterpret_cast<const jchar*>(units.data()), static_cast<jsize>(units.size()));
		}

		void TextBegin(i32 kind, bool multiline, std::string_view text, i32 selectionStart, i32 selectionEnd, u64 count) {
			WithActivity([&](JNIEnv* env, jobject activity) {
				jstring value = ToJavaString(env, text);
				env->CallStaticVoidMethod(_playerBridge, _textBegin, activity, static_cast<jint>(kind), multiline ? JNI_TRUE : JNI_FALSE, value,
										  static_cast<jint>(selectionStart), static_cast<jint>(selectionEnd), static_cast<jlong>(count));
				env->DeleteLocalRef(value);
			});
		}

		void TextSetState(std::string_view text, i32 selectionStart, i32 selectionEnd, u64 count) {
			WithActivity([&](JNIEnv* env, jobject activity) {
				jstring value = ToJavaString(env, text);
				env->CallStaticVoidMethod(_playerBridge, _textSetState, activity, value, static_cast<jint>(selectionStart),
										  static_cast<jint>(selectionEnd), static_cast<jlong>(count));
				env->DeleteLocalRef(value);
			});
		}

		void TextEnd() {
			CallWithActivity(_textEnd, 0, false);
		}

		i32 Orientation() {
			i32 orientation = 0;
			WithActivity([&](JNIEnv* env, jobject activity) {
				orientation = static_cast<i32>(env->CallStaticIntMethod(_playerBridge, _orientation, activity));
			});
			return orientation;
		}

		void SetOrientation(i32 orientation) {
			CallWithActivity(_setOrientation, static_cast<jint>(orientation), true);
		}

		void SetKeepAwake(bool keepAwake) {
			WithActivity([&](JNIEnv* env, jobject activity) {
				env->CallStaticVoidMethod(_playerBridge, _setKeepAwake, activity, keepAwake ? JNI_TRUE : JNI_FALSE);
			});
		}

		bool HasVibrator() {
			bool has = false;
			WithActivity([&](JNIEnv* env, jobject activity) { has = env->CallStaticBooleanMethod(_playerBridge, _hasVibrator, activity) != JNI_FALSE; });
			return has;
		}

		void Vibrate(i64 milliseconds, i32 amplitude) {
			WithActivity([&](JNIEnv* env, jobject activity) {
				env->CallStaticVoidMethod(_playerBridge, _vibrate, activity, static_cast<jlong>(milliseconds), static_cast<jint>(amplitude));
			});
		}

		void CancelVibration() {
			CallWithActivity(_cancelVibration, 0, false);
		}

		i32 PermissionStatus(std::string_view name) {
			i32 status = 1;
			WithActivity([&](JNIEnv* env, jobject activity) {
				jstring value = ToJavaString(env, name);
				status = static_cast<i32>(env->CallStaticIntMethod(_playerBridge, _permissionStatus, activity, value));
				env->DeleteLocalRef(value);
			});
			return status;
		}

		void RequestPermission(std::string_view name) {
			WithActivity([&](JNIEnv* env, jobject activity) {
				jstring value = ToJavaString(env, name);
				env->CallStaticVoidMethod(_playerBridge, _requestPermission, activity, value);
				env->DeleteLocalRef(value);
			});
		}

		bool OpenURL(std::string_view url) {
			bool opened = false;
			WithActivity([&](JNIEnv* env, jobject activity) {
				jstring value = ToJavaString(env, url);
				opened = env->CallStaticBooleanMethod(_playerBridge, _openURL, activity, value) != JNI_FALSE;
				env->DeleteLocalRef(value);
			});
			return opened;
		}

		bool ShowErrorDialog(std::string_view title, std::string_view text) {
			bool shown = false;
			WithActivity([&](JNIEnv* env, jobject activity) {
				jstring caption = ToJavaString(env, title);
				jstring message = ToJavaString(env, text);
				env->CallStaticVoidMethod(_playerBridge, _showErrorDialog, activity, caption, message);
				env->DeleteLocalRef(message);
				env->DeleteLocalRef(caption);
				shown = true;
			});
			return shown;
		}

		void CapturePointer(bool captured) {
			WithActivity([&](JNIEnv* env, jobject activity) {
				env->CallStaticVoidMethod(_playerBridge, _capturePointer, activity, captured ? JNI_TRUE : JNI_FALSE);
			});
		}

		bool SetClipboardText(std::string_view text) {
			bool set = false;
			WithActivity([&](JNIEnv* env, jobject activity) {
				jstring value = ToJavaString(env, text);
				set = env->CallStaticBooleanMethod(_playerBridge, _setClipboardText, activity, value) != JNI_FALSE;
				env->DeleteLocalRef(value);
			});
			return set;
		}

		str ClipboardText() {
			str text;
			WithActivity([&](JNIEnv* env, jobject activity) {
				auto* value = static_cast<jstring>(env->CallStaticObjectMethod(_playerBridge, _clipboardText, activity));
				text = ToUTF8(env, value);
				if (value) {
					env->DeleteLocalRef(value);
				}
			});
			return text;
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

		void JNICALL NativeTextState(JNIEnv* env, jclass, jstring text, jint selectionStart, jint selectionEnd, jint composingStart,
									 jint composingEnd, jlong stamp) {
			const jsize length = text ? env->GetStringLength(text) : 0;
			const jchar* chars = text ? env->GetStringChars(text, nullptr) : nullptr;
			const std::u16string_view units(reinterpret_cast<const char16_t*>(chars), static_cast<size_t>(length));
			auto* payload = New<TextStateRecord>(MemTag::Platform);
			payload->state.text = UTF16ToUTF8(units);
			payload->state.selectionStart = CodePointsBeforeUTF16(units, selectionStart);
			payload->state.selectionEnd = CodePointsBeforeUTF16(units, selectionEnd);
			if (composingStart >= 0 && composingEnd > composingStart) {
				payload->state.composingStart = static_cast<i32>(CodePointsBeforeUTF16(units, composingStart));
				payload->state.composingEnd = static_cast<i32>(CodePointsBeforeUTF16(units, composingEnd));
			}
			payload->stamp = static_cast<u64>(stamp);
			if (chars) {
				env->ReleaseStringChars(text, chars);
			}
			Post(RecordKind::TextState, 0, 0, 0, payload);
		}

		void JNICALL NativeTextSubmit(JNIEnv*, jclass) {
			Post(RecordKind::TextSubmit);
		}

		void JNICALL NativeInsets(JNIEnv*, jclass, jint left, jint top, jint right, jint bottom) {
			Record record;
			record.kind = RecordKind::Insets;
			record.input.axes[0] = static_cast<f32>(left);
			record.input.axes[1] = static_cast<f32>(top);
			record.input.axes[2] = static_cast<f32>(right);
			record.input.axes[3] = static_cast<f32>(bottom);
			GetBridge().GetQueue().Post(record);
		}

		void JNICALL NativePermissionAnswered(JNIEnv* env, jclass, jstring name, jboolean granted) {
			auto* payload = New<PermissionRecord>(MemTag::Platform);
			payload->name = ToUTF8(env, name);
			payload->granted = granted != JNI_FALSE;
			Post(RecordKind::PermissionAnswered, 0, 0, 0, payload);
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
		{"nativeTextState", "(Ljava/lang/String;IIIIJ)V", reinterpret_cast<void*>(&NativeTextState)},
		{"nativeTextSubmit", "()V", reinterpret_cast<void*>(&NativeTextSubmit)},
		{"nativeInsets", "(IIII)V", reinterpret_cast<void*>(&NativeInsets)},
		{"nativePermissionAnswered", "(Ljava/lang/String;Z)V", reinterpret_cast<void*>(&NativePermissionAnswered)},
	};
	if (env->RegisterNatives(_playerBridge, natives, static_cast<jint>(std::size(natives))) != JNI_OK) {
		return Refuse(env, std::format("{} lacks a native method of this engine. Package this engine's classes.dex", BRIDGE_CLASS));
	}
	_finish = env->GetStaticMethodID(_playerBridge, "finish", "(Landroid/app/Activity;)V");
	_gameExited = env->GetStaticMethodID(_playerBridge, "onGameExited", "(Landroid/app/Activity;I)V");
	_refreshRate = env->GetStaticMethodID(_playerBridge, "refreshRate", "(Landroid/app/Activity;)F");
	_setClipboardText = env->GetStaticMethodID(_playerBridge, "setClipboardText", "(Landroid/app/Activity;Ljava/lang/String;)Z");
	_clipboardText = env->GetStaticMethodID(_playerBridge, "clipboardText", "(Landroid/app/Activity;)Ljava/lang/String;");
	_capturePointer = env->GetStaticMethodID(_playerBridge, "capturePointer", "(Landroid/app/Activity;Z)V");
	_textBegin = env->GetStaticMethodID(_playerBridge, "textBegin", "(Landroid/app/Activity;IZLjava/lang/String;IIJ)V");
	_textSetState = env->GetStaticMethodID(_playerBridge, "textSetState", "(Landroid/app/Activity;Ljava/lang/String;IIJ)V");
	_textEnd = env->GetStaticMethodID(_playerBridge, "textEnd", "(Landroid/app/Activity;)V");
	_orientation = env->GetStaticMethodID(_playerBridge, "orientation", "(Landroid/app/Activity;)I");
	_setOrientation = env->GetStaticMethodID(_playerBridge, "setOrientation", "(Landroid/app/Activity;I)V");
	_setKeepAwake = env->GetStaticMethodID(_playerBridge, "setKeepAwake", "(Landroid/app/Activity;Z)V");
	_hasVibrator = env->GetStaticMethodID(_playerBridge, "hasVibrator", "(Landroid/app/Activity;)Z");
	_vibrate = env->GetStaticMethodID(_playerBridge, "vibrate", "(Landroid/app/Activity;JI)V");
	_cancelVibration = env->GetStaticMethodID(_playerBridge, "cancelVibration", "(Landroid/app/Activity;)V");
	_permissionStatus = env->GetStaticMethodID(_playerBridge, "permissionStatus", "(Landroid/app/Activity;Ljava/lang/String;)I");
	_requestPermission = env->GetStaticMethodID(_playerBridge, "requestPermission", "(Landroid/app/Activity;Ljava/lang/String;)V");
	_openURL = env->GetStaticMethodID(_playerBridge, "openURL", "(Landroid/app/Activity;Ljava/lang/String;)Z");
	_showErrorDialog = env->GetStaticMethodID(_playerBridge, "showErrorDialog", "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;)V");
	if (!_finish || !_gameExited || !_refreshRate || !_textBegin || !_textSetState || !_textEnd || !_orientation || !_setOrientation ||
		!_setKeepAwake || !_hasVibrator || !_vibrate || !_cancelVibration || !_permissionStatus || !_requestPermission || !_openURL ||
		!_capturePointer || !_showErrorDialog ||
		!_setClipboardText || !_clipboardText) {
		return Refuse(env, std::format("{} lacks a method this engine calls. Package this engine's classes.dex", BRIDGE_CLASS));
	}
	jclass classClass = env->FindClass("java/lang/Class");
	const jmethodID getClassLoader = classClass ? env->GetMethodID(classClass, "getClassLoader", "()Ljava/lang/ClassLoader;") : nullptr;
	jobject loader = getClassLoader ? env->CallObjectMethod(_playerBridge, getClassLoader) : nullptr;
	if (!loader) {
		return Refuse(env, std::format("{} has no class loader", BRIDGE_CLASS));
	}
	SetClassLoader(env->NewGlobalRef(loader));
	env->DeleteLocalRef(loader);
	env->DeleteLocalRef(classClass);
	_vm = vm;
	SetVM(vm);
	JavaHooks hooks;
	hooks.attachThread = &AttachThread;
	hooks.gameExited = &GameExited;
	hooks.finishActivity = &FinishActivity;
	hooks.releaseReference = &ReleaseReference;
	hooks.refreshRate = &RefreshRate;
	hooks.setClipboardText = &SetClipboardText;
	hooks.clipboardText = &ClipboardText;
	hooks.capturePointer = &CapturePointer;
	hooks.textBegin = &TextBegin;
	hooks.textSetState = &TextSetState;
	hooks.textEnd = &TextEnd;
	hooks.orientation = &Orientation;
	hooks.setOrientation = &SetOrientation;
	hooks.setKeepAwake = &SetKeepAwake;
	hooks.hasVibrator = &HasVibrator;
	hooks.vibrate = &Vibrate;
	hooks.cancelVibration = &CancelVibration;
	hooks.permissionStatus = &PermissionStatus;
	hooks.requestPermission = &RequestPermission;
	hooks.openURL = &OpenURL;
	hooks.showErrorDialog = &ShowErrorDialog;
	GetBridge().SetHooks(hooks);
	return JNI_VERSION_1_6;
}
