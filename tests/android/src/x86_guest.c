/* A tiny x86_64 Mach-O function that returns a value and touches memory, so
   we can call it through ocerz_vm_call and check the result. */
long add3(long a, long b, long c) { return a + b + c; }
