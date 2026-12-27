// The 10.3.1 Dinkumware <new> declares placement delete without exporting
// definitions in libcpp.so.4. C++ requires these no-op counterparts when a
// placement-constructed Qt container element throws during construction.
#ifdef __QNXNTO__
#include <new>
void operator delete(void *, void *) throw() {}
void operator delete[](void *, void *) throw() {}
#endif
