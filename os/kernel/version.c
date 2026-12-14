// Monocs の版（2026-12-15）。tools/version.sh が Release のタグ（vYYYY.MM.DD）と git から build/gen/version.h を作る。
// 版が変わったときにコンパイルし直すのは、このファイルだけ
#include "version.h"
#include "../../build/gen/version.h"

const char monocs_version[] = MONOCS_VERSION;
