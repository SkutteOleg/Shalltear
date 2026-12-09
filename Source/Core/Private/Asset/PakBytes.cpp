#include "Shalltear/Core/Asset/PakFormat.h"

namespace Shalltear::PakReadDetail {

	void AssignBytes(Vector<u8>& out, const u8* bytes, size_t size) {
		out.assign(bytes, bytes + size);
	}

} // namespace Shalltear::PakReadDetail
