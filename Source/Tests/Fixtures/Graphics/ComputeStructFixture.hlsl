#pragma shalltear_kernel

struct Item {
	float2 pair;
	uint tag;
	float weight;
};

struct Record {
	float4 head;
	float3 position;
	uint flags;
	Item items[2];
	float4 rows[2];
	float4x4 basis;
	row_major float4x4 turn;
	uint64_t next;
	float2 tail;
};

struct RecordPush {
	uint64_t source;
	uint64_t target;
	uint count;
	uint padding;
};
[[vk::push_constant]] RecordPush push;

[[vk::binding(0, 0)]] RWByteAddressBuffer values;
[[vk::binding(1, 0)]] StructuredBuffer<Record> records;

void WriteRecord(uint at, Record record) {
	values.Store4(at, asuint(record.head));
	values.Store3(at + 16, asuint(record.position));
	values.Store(at + 28, record.flags);
	[unroll] for (uint item = 0; item < 2; ++item) {
		values.Store2(at + 32 + item * 16, asuint(record.items[item].pair));
		values.Store2(at + 40 + item * 16, uint2(record.items[item].tag, asuint(record.items[item].weight)));
	}
	[unroll] for (uint row = 0; row < 2; ++row) {
		values.Store4(at + 64 + row * 16, asuint(record.rows[row]));
	}
	[unroll] for (uint basisRow = 0; basisRow < 4; ++basisRow) {
		values.Store4(at + 96 + basisRow * 16, asuint(record.basis[basisRow]));
	}
	[unroll] for (uint turnRow = 0; turnRow < 4; ++turnRow) {
		values.Store4(at + 160 + turnRow * 16, asuint(record.turn[turnRow]));
	}
	values.Store2(at + 224, uint2(uint(record.next), uint(record.next >> 32)));
	values.Store2(at + 232, asuint(record.tail));
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
	if (id.x >= push.count) {
		return;
	}
	const Record loaded = vk::RawBufferLoad<Record>(push.source + uint64_t(id.x) * 240, 16);
	const Record bound = records[id.x];
	WriteRecord(id.x * 480, loaded);
	WriteRecord(id.x * 480 + 240, bound);
	vk::RawBufferStore<Record>(push.target + uint64_t(id.x) * 240, bound, 16);
}
