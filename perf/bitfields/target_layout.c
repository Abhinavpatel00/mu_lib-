/* target_layout.c — freestanding cross-target layout probe.
 *
 * Compile to LLVM IR for different targets (no system headers needed):
 *   clang -target x86_64-pc-windows-msvc -std=c11 -O2 -S -emit-llvm \
 *         target_layout.c -o -
 *
 * Each array's length is sizeof(struct X); inspect the emitted [N x i8]
 * globals. See RESULTS.md for the recorded table.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

struct A { u32 a : 3; u32 b : 30; };
struct B { u8 a : 4; u32 b : 20; };
struct C { u32 a : 3; u64 b : 3; };
struct D { u8 a : 4; u16 b : 4; u32 c : 4; };
struct E { u32 a : 1; u32 : 0; u32 b : 1; };
struct G { int a : 3; };
struct H { u8 a : 1; u8 b : 1; };
struct I { u32 a : 1; u32 b : 1; };

char size_A[sizeof(struct A)];
char size_B[sizeof(struct B)];
char size_C[sizeof(struct C)];
char size_D[sizeof(struct D)];
char size_E[sizeof(struct E)];
char size_H[sizeof(struct H)];
char size_I[sizeof(struct I)];
char align_C[_Alignof(struct C)];

int signedness_G(void) {
    struct G g;
    g.a = 7;
    return g.a;
}
