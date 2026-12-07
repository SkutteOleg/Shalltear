#include "PlayerEntry.h"

extern "C" void ShalltearHostShowEnded(int code);

int main(int argc, char* argv[]) {
	const int code = Shalltear::RunEntry(argc, argv);
	ShalltearHostShowEnded(code);
	return code;
}
