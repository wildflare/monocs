# 7. Using all the cores

[日本語](../../tutorial/07-cores.md) | English

The Zero 2 W's CPU has 4 cores. A program written in the usual way uses one of them. In this chapter you split one calculation across several cores to make it faster.

Parts: none.

## 7.1 The cores on Monocs

| Core | Used by |
|---|---|
| Core 0 | The program's main (and the shell) |
| Cores 1 and 2 | Threads the program creates |
| Core 3 | Services (networking and other background work) |

When you create a thread, Monocs gives it a whole free core. There is nobody to compete with for the core, so the thread runs without being stopped (this is also why the period in chapter 5 was so precise). You can create more threads than there are free cores (normally 2), but then they take turns on cores 1 and 2, so each one stops while the others run.

You can ask how many cores are available with `sysconf(_SC_NPROCESSORS_ONLN)` (normally 3, including main's).

## 7.2 On one core

`count_primes.c` counts the primes from 2 to 3 million. Whether a number is prime is checked by trying to divide it by 2, 3, and so on (`is_prime`).

```c
static long count_simple(void)
{
    long count = 0;
    for (int n = 2; n <= N; n++)
        count += is_prime(n);
    return count;
}
```

```
/root/tut> run count_primes.c
simple: 216816 primes up to 3000000, 3929 ms
```

## 7.3 Splitting with pthreads

Create threads with `pthread_create` and split the work (the same functions as on Linux). Here, with `cores` as the number of available cores, thread i takes "the numbers from i + 2, skipping cores at a time". main does one share of the work too.

```c
struct job {
    int start, step;
    long count;
};

static void *worker(void *arg)
{
    struct job *j = arg;
    for (int n = j->start; n <= N; n += j->step)
        j->count += is_prime(n);
    return NULL;
}
...
for (int i = 1; i < cores; i++) {
    jobs[i] = (struct job){2 + i, cores, 0};
    pthread_create(&t[i], NULL, worker, &jobs[i]);
}
jobs[0] = (struct job){2, cores, 0};
worker(&jobs[0]);                     // main works too
for (int i = 1; i < cores; i++) {
    pthread_join(t[i], NULL);         // wait for it to finish
    count += jobs[i].count;
}
```

```
/root/tut> run count_primes.c threads
threads: 216816 primes up to 3000000, 1952 ms (3 cores)
```

There are 3 cores, but it is only twice as fast. Why?

Splitting by taking every third number gives these shares:

- main: 2, 5, 8, 11, … (numbers that leave 2 when divided by 3)
- thread 1: 3, 6, 9, 12, … (multiples of 3)
- thread 2: 4, 7, 10, 13, … (numbers that leave 1 when divided by 3)

Apart from 3 itself, all of thread 1's numbers are multiples of 3, and one or two divisions show they are not prime. Thread 1 finished almost at once, and the other two kept working. Work being shared unevenly like this is called **load imbalance**.

## 7.4 Splitting with OpenMP

Now the same thing with OpenMP. You only add one line before the for.

```c
static long count_omp(void)
{
    long count = 0;
#pragma omp parallel for reduction(+ : count) schedule(dynamic, 10000)
    for (int n = 2; n <= N; n++)
        count += is_prime(n);
    return count;
}
```

Run it with `-fopenmp`.

```
/root/tut> run -fopenmp count_primes.c omp
omp: 216816 primes up to 3000000, 1320 ms
```

Three times as fast as one core.

- `#pragma omp parallel for` splits the iterations of the for across the cores.
- `reduction(+ : count)` adds up each core's `count` at the end (without it, the cores would overwrite each other's `count` and corrupt it).
- `schedule(dynamic, 10000)` hands out chunks of 10,000 iterations to whichever core is free next. Even when the work is uneven, a core that finishes early takes the next chunk, so everyone works until the end.

OpenMP is written the same way as with GCC and clang. Without `-fopenmp`, the `#pragma` line is skipped and the program runs on one core.

## 7.5 Looking with time

The shell's `time` shows the elapsed time and the total time the cores worked (displayed as in bash).

```
/root/tut> time run -fopenmp count_primes.c omp
omp: 216816 primes up to 3000000, 1321 ms

real	0m1.322s
user	0m3.942s
sys	0m0.000s
```

`real` is the elapsed time and `user` the total time of the cores used. `user` is about 3 times `real`, which shows that all 3 cores worked without a break.

## 7.6 Try it

- Fix the pthread version so the work is not uneven. Hint: instead of dealing out numbers in a fixed pattern, share "the next number to check" among everyone and let each thread fetch work (take 1000 at a time with `atomic_fetch_add` from `<stdatomic.h>`).
- What happens if you change OpenMP's `schedule(dynamic, 10000)` to `schedule(static)`? (static splits the iterations into equal parts at the start; larger numbers take longer to check.)

## Summary

- On Monocs, a thread uses a whole free core (normally 2 threads; with more, they take turns on cores 1 and 2).
- Split the work yourself with `pthread_create` and `pthread_join`, or let `#pragma omp parallel for` split it (`-fopenmp`).
- Uneven work does not get faster. Check with `user` and `real` from `time`.

Next is [8. Computing on the GPU](08-gpu.md).
