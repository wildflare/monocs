// slimcc のコマンド: リンカ（ld）を呼ぶ

#include "main_int.h"

static char *find_file(const char *pattern) {
  char *path = NULL;
  glob_t buf = {0};
  glob(pattern, 0, NULL, &buf);
  if (buf.gl_pathc > 0)
    path = strdup(buf.gl_pathv[buf.gl_pathc - 1]);
  globfree(&buf);
  return path;
}

char *find_dir_w_file(const char *pattern) {
  static char *path;
  if (!path) {
    path = find_file(pattern);
    if (!path)
      return NULL;
    path = dirname(path);
  }
  return path;
}

bool file_exists(const char *path) {
  struct stat st;
  return !stat(path, &st);
}

typedef enum {
  LT_RELO,
  LT_SHARED,
  LT_DYNAMIC,
  LT_STATIC_PIE,
  LT_STATIC,
  LT_PIE,
} LinkType;

static LinkType link_type_gnustyle(void) {
  if (opt_r)
    return LT_RELO;
  if (opt_shared)
    return LT_SHARED;
  if (opt_static_pie)
    return LT_STATIC_PIE;
  if (opt_static)
    return LT_STATIC;
  if (opt_pie)
    return LT_PIE;
  return LT_DYNAMIC;
}

static void ldarg_gnu_base(StringArray *arr, const char *output) {
  strarray_push(arr, opt_use_ld ? opt_use_ld : default_ld);
  strarray_push(arr, "-o");
  strarray_push(arr, output);
  strarray_push(arr, "-m");
  strarray_push(arr, "aarch64linux");
  strarray_push(arr, "--eh-frame-hdr");

  if (opt_s)
    strarray_push(arr, "-s");
}

static void ldarg_gnu_linktype(StringArray *arr, LinkType lt, const char *ldso_path) {
  switch (lt) {
  case LT_RELO:       strarray_push(arr, "-r"); break;
  case LT_SHARED:     strarray_push(arr, "-shared"); break;
  case LT_STATIC:     strarray_push(arr, "-static"); break;
  case LT_STATIC_PIE: strarray_push(arr, "-static");
  case LT_PIE:        strarray_push(arr, "-pie"); break;
  }

  switch (lt) {
  case LT_STATIC_PIE: {
    strarray_push(arr, "-no-dynamic-linker");
    break;
  }
  case LT_DYNAMIC:
  case LT_SHARED:
  case LT_PIE:
    if (ldso_path) {
      if (opt_rdynamic)
        strarray_push(arr, "--export-dynamic");

      strarray_push(arr, "-dynamic-linker");
      strarray_push(arr, ldso_path);
    }
  }
}

static void ldarg_gnu_crtbegin(StringArray *arr, LinkType lt, const char *gcc_libpath) {
  if (gcc_libpath) {
    switch (lt) {
    case LT_STATIC_PIE:
    case LT_SHARED:
    case LT_PIE:        strarray_push(arr, format("%s/crtbeginS.o", gcc_libpath)); break;
    case LT_STATIC:     strarray_push(arr, format("%s/crtbeginT.o", gcc_libpath)); break;
    case LT_DYNAMIC:    strarray_push(arr, format("%s/crtbegin.o", gcc_libpath)); break;
    }
  }
}

static void ldarg_gnu_inputs(StringArray *arr, StringArray *paths, StringArray *args) {
  for (int i = 0; i < paths->len; i++) {
    strarray_push(arr, "-L");
    strarray_push(arr, paths->data[i]);
  }

  for (int i = 0; i < args->len; i++)
    strarray_push(arr, args->data[i]);
}

static void link_libgcc(StringArray *arr, bool has_libgcc, bool is_static) {
  if (!has_libgcc)
    return;
  strarray_push(arr, "-lgcc");

  if (is_static) {
    strarray_push(arr, "-lgcc_eh");
  } else {
    strarray_push(arr, "--push-state");
    strarray_push(arr, "--as-needed");
    strarray_push(arr, "-lgcc_s");
    strarray_push(arr, "--pop-state");
  }
}

static void link_libc(StringArray *arr) {
  if (opt_pthread)
    strarray_push(arr, "-lpthread");
  if (!opt_nolibc) {
    strarray_push(arr, "-lc");
    strarray_push(arr, "--push-state");
    strarray_push(arr, "--as-needed");
    strarray_push(arr, "-lm");
    strarray_push(arr, "--pop-state");
  }
}

static void ldarg_gnu_lc_lgcc(StringArray *arr, LinkType lt, bool has_libgcc) {
  if (lt == LT_STATIC_PIE || lt == LT_STATIC) {
    strarray_push(arr, "--start-group");
    link_libgcc(arr, has_libgcc, true);
    link_libc(arr);
    strarray_push(arr, "--end-group");
  } else {
    link_libgcc(arr, has_libgcc, opt_static_libgcc);
    link_libc(arr);
    link_libgcc(arr, has_libgcc, opt_static_libgcc);
  }
}

static void ldarg_gnu_crtend(StringArray *arr, LinkType lt, const char *gcc_libpath) {
  if (gcc_libpath) {
    switch (lt) {
    case LT_STATIC_PIE:
    case LT_SHARED:
    case LT_PIE:        strarray_push(arr, format("%s/crtendS.o", gcc_libpath)); break;
    case LT_STATIC:
    case LT_DYNAMIC:    strarray_push(arr, format("%s/crtend.o", gcc_libpath)); break;
    }
  }
}

void run_linker_gnustyle(StringArray *paths, StringArray *args, const char *output,
                         const char *ldso_path, const char *libpath,
                         const char *gcc_libpath) {
  StringArray arr = {0};

  ldarg_gnu_base(&arr, output);

  LinkType lt = link_type_gnustyle();

  ldarg_gnu_linktype(&arr, lt, ldso_path);

  if (!opt_nostartfiles && lt != LT_RELO) {
    switch (lt) {
    case LT_STATIC_PIE: strarray_push(&arr, format("%s/rcrt1.o", libpath)); break;
    case LT_PIE:        strarray_push(&arr, format("%s/Scrt1.o", libpath)); break;
    case LT_STATIC:
    case LT_DYNAMIC:    strarray_push(&arr, format("%s/crt1.o", libpath)); break;
    }
    strarray_push(&arr, format("%s/crti.o", libpath));

    ldarg_gnu_crtbegin(&arr, lt, gcc_libpath);
  }

  ldarg_gnu_inputs(&arr, paths, args);

  if (!opt_nostartfiles && lt != LT_RELO) {
    ldarg_gnu_lc_lgcc(&arr, lt, gcc_libpath);

    ldarg_gnu_crtend(&arr, lt, gcc_libpath);

    strarray_push(&arr, format("%s/crtn.o", libpath));
  }

  strarray_push(&arr, NULL);

  run_subprocess(arr.data);
}
