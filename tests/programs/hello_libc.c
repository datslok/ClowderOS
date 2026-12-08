// An ordinary C program, linked by hand with musl (external/musl-hello/) and with glibc (kept only on a PC), never by
// make: docs/architecture/external.md says how. The number takes each libc's floating-point printing.
extern int printf(const char *format, ...);

int main(int argc, char **argv) {
    printf("%s: hello from libc, %d arguments, the last %s, pi %.3f\n", argv[0], argc, argv[argc - 1], 3.14159);
    return 0;
}
