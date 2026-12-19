#include "orca_http.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

bool orcaLoadHTML(const char *path, char *buffer, size_t capacity) {
	if(path == NULL || buffer == NULL || capacity == 0) return false;

	FILE *fp = fopen(path, "rb");
	if(!fp) {
		return false;
	}

	if(fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return false;
	}

	long size = ftell(fp);
	if(size < 0) {
		fclose(fp);
		return false;
	}
	if((unsigned long)size >= capacity) {
		fclose(fp);
		return false;
	}

	rewind(fp);

	size_t read = fread(buffer, 1, (size_t)size, fp);
	if(read != (size_t)size || ferror(fp)) {
		fclose(fp);
		return false;
	}

	buffer[read] = '\0';

	fclose(fp);
	return true;
}
