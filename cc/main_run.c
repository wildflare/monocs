// slimcc のコマンド: ファイルと子のプロセス、アセンブラ

#include "main_int.h"

static StringArray tmpfiles;
static const char *tmp_folder;
static bool is_fork_child;

FILE *open_file(const char *path) {
  if (!strcmp(path, "-"))
    return stdout;

  FILE *out = fopen(path, "w");
  if (!out)
    error("cannot open output file: %s: %s", path, strerror(errno));
  return out;
}

void cleanup_exit(int status) {
  if (is_fork_child)
    _exit(status);

  for (int i = 0; i < tmpfiles.len; i++)
    unlink(tmpfiles.data[i]);
  if (tmp_folder)
    rmdir(tmp_folder);

#if defined(CHECK_MEMUSE)
  {
    int64_t accum = 0;
    struct rusage stat;
    getrusage(RUSAGE_SELF, &stat);
    accum += stat.ru_maxrss;
    getrusage(RUSAGE_CHILDREN, &stat);
    accum += stat.ru_maxrss;
    if (accum > 5000 * 1024)
      status = 5;
  }
#endif

  exit(status);
}

char *create_tmpfile(void) {
  if (!tmp_folder) {
    tmp_folder = mkdtemp(strdup("/tmp/slimcc-XXXXXX"));
    if (!tmp_folder)
      error("mkdtemp failed: %s", strerror(errno));
  }
  static int64_t i;
  char *path = format("%s/%" PRIi64, tmp_folder, i++);

  strarray_push(&tmpfiles, path);
  return path;
}

static char *create_pipefile(void) {
  char *path = create_tmpfile();
  if (mkfifo(path, (S_IRUSR | S_IWUSR)) == -1)
    error("mkfifo failed: %s", strerror(errno));
  return path;
}

void run_subprocess(const char **argv) {
  if (opt_verbose) {
    fprintf(stderr, "\"%s\"", argv[0]);
    for (int i = 1; argv[i]; i++)
      fprintf(stderr, " \"%s\"", argv[i]);
    fprintf(stderr, "\n");

    if (opt_verbose_noop)
      return;
  }

  extern char **environ;
  pid_t id;
  int status;
  if (posix_spawnp(&id, argv[0], NULL, NULL, (char *const *)argv, environ) ||
      waitpid(id, &status, 0) <= 0 ||
      status != 0) {
    fprintf(stderr, "exec failed: %s\n", argv[0]);
    cleanup_exit(1);
  }
}

static int fork_cc1(const char *input, const char *output, bool is_asm_pp) {
  pid_t id = fork();
  if (id == 0) {
    is_fork_child = true;
    cc1(input, output, is_asm_pp);
    _exit(0);
  }
  return id;
}

void run_cc1(const char *input, const char *output, bool is_asm_pp) {
  if (opt_verbose_noop)
    return;

  if (nofork) {
    cc1(input, output, is_asm_pp);
    return;
  }

  int id = fork_cc1(input, output, is_asm_pp);

  int status;
  if (waitpid(id, &status, 0) <= 0 || status != 0)
    cleanup_exit(1);
}

void run_cc1_as(const char *input, const char *output, bool is_asm_pp) {
  if (opt_slimcc_direct && opt_integrated_as && !opt_g && !opt_use_as && !opt_pipe && !opt_verbose_noop &&
      !is_asm_pp && !opt_M && !opt_MD) {
    cc1_make_obj = true;
    run_cc1(input, output, is_asm_pp);
    cc1_make_obj = false;
    return;
  }
  if (opt_verbose_noop) {
    char *tmp = create_tmpfile();
    run_assembler(&as_args, tmp, output);
    return;
  }

  if (opt_pipe) {
    char *tmp = create_pipefile();
    int id = fork_cc1(input, tmp, is_asm_pp);
    run_assembler(&as_args, tmp, output);

    int status;
    if (waitpid(id, &status, 0) <= 0 || status != 0)
      cleanup_exit(1);
    return;
  }

  char *tmp = create_tmpfile();
  run_cc1(input, tmp, is_asm_pp);
  run_assembler(&as_args, tmp, output);
}

char *read_whole_file(const char *path) {
  FILE *fp = fopen(path, "r");
  if (!fp)
    error("cannot open %s: %s", path, strerror(errno));
  char *buf;
  size_t len;
  FILE *mem = open_memstream(&buf, &len);
  char tmp[4096];
  size_t n;
  while ((n = fread(tmp, 1, sizeof(tmp), fp)) > 0)
    fwrite(tmp, 1, n, mem);
  fclose(fp);
  fclose(mem);
  return buf;
}

static void run_integrated_assembler(const char *input, const char *output) {
  char *text = read_whole_file(input);
  AsmObj *obj = asm_assemble(text, input);
  FILE *out = open_file(output);
  asm_write_elf(obj, out);
  close_file(out);
  free(text);
}

void run_assembler_gnustyle(StringArray *args, const char *input, const char *output) {
  if (opt_integrated_as && !opt_g && !opt_use_as) {
    if (opt_verbose)
      fprintf(stderr, "(integrated assembler) %s -o %s\n", input, output);
    if (!opt_verbose_noop)
      run_integrated_assembler(input, output);
    return;
  }

  StringArray arr = {0};

  strarray_push(&arr, opt_use_as ? opt_use_as : default_as);
  strarray_push(&arr, input);
  strarray_push(&arr, "-o");
  strarray_push(&arr, output);
  strarray_push(&arr, "--fatal-warnings");

  for (int i = 0; i < args->len; i++)
    strarray_push(&arr, args->data[i]);

  strarray_push(&arr, NULL);

  run_subprocess(arr.data);
}
