#pragma once

#include "Shalltear.h"

// device readout (an HTTPS answer/GPU/frame time/battery)
class StatusBoard : public Behavior {
public:
	SLT_REFLECT_COMPONENT(StatusBoard, Behavior)
	SLT_REFLECT_FIELD(url)
	SLT_END_REFLECT()

	str url = "https://example.com/";

	const str &GetNetworkLine() const { return _network; }
	f32 GetFrameMilliseconds() const { return _frameMs; }

protected:
	void OnEnable() override;
	void OnDisable() override;
	void OnUpdate() override;

private:
	void Show(std::string_view id, std::string_view text);
	static str DescribeDevice();
	static str DescribeSystem();
	static str DescribeWireframe();
	static str ReadBattery();

	Net::HTTP::RequestId _request = 0;
	str _network;
	f32 _frameMs = 0.0f;
	f32 _sinceShown = 0.0f;
};
