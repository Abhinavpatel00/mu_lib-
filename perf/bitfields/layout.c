/* layout.c — inspect C bit-field layout/signedness on the host compiler.
 * Build: cc -std=c11 -O2 -Wall -Wextra -Werror -o layout layout.c
 */
#include <stdalign.h>
#include <stdio.h>

struct A { unsigned a : 3; unsigned b : 30; };
struct B { unsigned char a : 4; unsigned int b : 20; };
struct C { unsigned int a : 3; unsigned long long b : 3; };
struct D { unsigned char a : 4; unsigned short b : 4; unsigned int c : 4; };
struct E { unsigned a : 1; unsigned : 0; unsigned b : 1; };
struct G { int a : 3; };
struct H { unsigned char a : 1; unsigned char b : 1; };
struct I { unsigned a : 1; unsigned b : 1; };

#define SHOW(S) printf("%-2s sizeof=%2zu alignof=%2zu\n", #S, sizeof(struct S), alignof(struct S))

int main(void) {
    SHOW(A); SHOW(B); SHOW(C); SHOW(D); SHOW(E); SHOW(G); SHOW(H); SHOW(I);
    volatile int seven = 7;
    struct G g = {0};
    g.a = seven;
    printf("plain int:3 assigned 7 -> %d (%s)\n", g.a, g.a < 0 ? "signed" : "unsigned");
    printf("adjacent char bit-fields: struct H sizeof=%zu, both fields live in that one byte\n",
           sizeof(struct H));
    return 0;
}
