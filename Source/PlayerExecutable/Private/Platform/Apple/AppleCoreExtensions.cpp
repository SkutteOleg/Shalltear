// Mach-O ld64 requires a definition for weak symbols without -undefined dynamic_lookup
extern "C" __attribute__((weak)) void ShalltearRegisterCoreExtensions(const void*) {
}
