namespace Shalltear;

/// <summary>Handles passed to platform code (JNI on Android).</summary>
public partial struct NativeApplicationHandle {
	/// <summary>JavaVM* of the process (0 off Android).</summary>
	public readonly nint JavaVM => (nint)javaVM;

	/// <summary>Activity's JNI global reference (valid until next frame, 0 off Android).</summary>
	public readonly nint Activity => (nint)activity;

	/// <summary>App's ClassLoader JNI global reference (for loading app classes from any thread, 0 off Android).</summary>
	public readonly nint ClassLoader => (nint)classLoader;
}
