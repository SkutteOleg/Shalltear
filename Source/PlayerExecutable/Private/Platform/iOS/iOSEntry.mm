#include "PlayerEntry.h"

extern "C" int ShalltearRunApplication(int argc, char** argv, int (*entry)(int, char**));

int main(int argc, char* argv[]) {
	return ShalltearRunApplication(argc, argv, &Shalltear::RunEntry);
}
