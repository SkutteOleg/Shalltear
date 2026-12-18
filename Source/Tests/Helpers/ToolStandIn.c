#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char** argv) {
	const char* receipt = getenv("SLT_TEST_STAND_IN_RECEIPT");
	const char* names = getenv("SLT_TEST_STAND_IN_VARIABLES");
	FILE* file = receipt ? fopen(receipt, "ab") : NULL;
	if (!file) {
		return 2;
	}
	fputs("RUN", file);
	for (int index = 1; index < argc; ++index) {
		fprintf(file, " %s", argv[index]);
	}
	fputc('\n', file);
	while (names && *names) {
		const char* end = strchr(names, ',');
		const size_t length = end ? (size_t)(end - names) : strlen(names);
		char name[128];
		if (length < sizeof(name)) {
			memcpy(name, names, length);
			name[length] = 0;
			const char* value = getenv(name);
			fprintf(file, "%s=%s\n", name, value ? value : "");
		}
		names = end ? end + 1 : NULL;
	}
	fputs("END\n", file);
	fclose(file);
	const char* copy = getenv("SLT_TEST_STAND_IN_COPY");
	if (copy && argc > 1) {
		FILE* from = fopen(copy, "rb");
		FILE* to = from ? fopen(argv[argc - 1], "wb") : NULL;
		char chunk[4096];
		size_t count = 0;
		while (to && (count = fread(chunk, 1, sizeof(chunk), from)) > 0) {
			fwrite(chunk, 1, count, to);
		}
		if (to) {
			fclose(to);
		}
		if (from) {
			fclose(from);
		}
	}
	const char* say = getenv("SLT_TEST_STAND_IN_SAY");
	const char* code = getenv("SLT_TEST_STAND_IN_EXIT");
	for (int index = argc - 1; index > 0; --index) {
		const char* word = argv[index];
		char name[160];
		size_t length = strlen(word);
		int plain = length > 0 && length < 64 && ((word[0] >= 'a' && word[0] <= 'z') || (word[0] >= 'A' && word[0] <= 'Z'));
		for (size_t at = 0; plain && at < length; ++at) {
			const char c = word[at];
			plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
		}
		if (!plain) {
			continue;
		}
		snprintf(name, sizeof(name), "SLT_TEST_STAND_IN_SAY_%s", word);
		for (char* at = name; *at; ++at) {
			*at = *at == '-' ? '_' : *at;
		}
		const char* said = getenv(name);
		if (!said) {
			continue;
		}
		say = said;
		snprintf(name, sizeof(name), "SLT_TEST_STAND_IN_EXIT_%s", word);
		for (char* at = name; *at; ++at) {
			*at = *at == '-' ? '_' : *at;
		}
		code = getenv(name);
		break;
	}
	if (say) {
		puts(say);
		fflush(stdout);
	}
	return code ? atoi(code) : 0;
}
