#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <span>
#include <string_view>

namespace Shalltear::iOSDevices {

	enum class DeviceKind : u8 {
		Simulator,
		Physical
	};

	struct Device {
		str identifier;
		str udid;
		str name;
		str runtimeVersion;
		str state;
		DeviceKind kind = DeviceKind::Simulator;
		bool ready = false;
	};

	SHALLTEAR_EDITOR_API void DeclareSettings();

	// xcrun simctl list devices available --json
	SHALLTEAR_EDITOR_API void ParseSimctlDevices(std::string_view json, Vector<Device>& out);

	// xcrun devicectl list devices --json-output <file>
	SHALLTEAR_EDITOR_API void ParseDevicectlDevices(std::string_view json, Vector<Device>& out);

	SHALLTEAR_EDITOR_API str DescribeDevice(const Device& device);

	SHALLTEAR_EDITOR_API str BuildOpenSimulatorCommand(std::string_view udid);

	SHALLTEAR_EDITOR_API bool ChooseDevice(std::span<const Device> devices, std::string_view identifier,
										   bool preferSimulator, Device& out, str& outError);

	SHALLTEAR_EDITOR_API bool ExtractAppFromIpa(const str& ipaPath, const str& extractDir, str& outAppPath, str& outError);

	SHALLTEAR_EDITOR_API bool ListDevices(Vector<Device>& out, str& outError);

	SHALLTEAR_EDITOR_API const IBuildDeviceRunner& GetDeviceRunner();

	SHALLTEAR_EDITOR_API void Shutdown();

} // namespace Shalltear::iOSDevices
