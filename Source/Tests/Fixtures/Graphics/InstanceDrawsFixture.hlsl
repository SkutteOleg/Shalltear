#pragma shalltear_kernel
#include "InstanceDraws.hlsli"

struct FixtureInstance {
	float4 axisX;
	float4 axisY;
	float4 axisZ;
	float4 position;
	float4 color;
};

struct FixturePush {
	ShalltearAddress source;
	ShalltearAddress draws;
	ShalltearInstanceDrawInfo info;
};
SHALLTEAR_PUSH_BLOCK(FixturePush, gFixture)

[numthreads(1, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
	FixtureInstance source = SHALLTEAR_LOAD(FixtureInstance, ShalltearAddressAdd(gFixture.source, id.x * 80u), 16);
	ShalltearInstance instance;
	instance.axisX = source.axisX.xyz;
	instance.axisY = source.axisY.xyz;
	instance.axisZ = source.axisZ.xyz;
	instance.positionWS = source.position.xyz;
	instance.color = source.color;
	ShalltearStoreInstanceDraw(gFixture.draws, id.x, instance, gFixture.info);
}
