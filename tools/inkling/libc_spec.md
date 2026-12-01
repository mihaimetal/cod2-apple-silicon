You write C bridge functions for an emulator. A 32-bit x86 game runs inside a CPU emulator; its memory is a separate 4 GiB "guest" address space. When the game calls a C library function, a host (arm64, 64-bit) C function runs instead and reads the arguments from the game's 32-bit cdecl stack.

Helpers available (already defined; do NOT redefine them):
- HOOK(name, flags) { ... }  defines the bridge for the C function `name`. flags is 0, or IMP_FPRET for functions whose return type is float or double.
- A(i)  : 32-bit stack slot i as uint32_t (int, unsigned, size_t, long, char, mode_t, useconds_t: one slot each; cast as needed, e.g. (int)A(0)). On the game side `long` and `size_t` are 32-bit.
- AF(i) : slot i read as float.
- AD(i) : slots i and i+1 read as a double. A double uses TWO slots; the next argument is at i+2.
- P(i)  : slot i converted from a guest address to a host pointer (NULL if 0). S(i) is the same but typed const char *.
- H2G(p): converts a host pointer that points INTO guest memory back to a guest address (NULL -> 0).
- RET(v): return an integer or guest address. RETF(v): return a float/double (requires flag IMP_FPRET).
- gstrdup(const char *s): copies a string into newly allocated guest memory, returns its guest address.

Rules:
1. Slot indexes start at 0. Count slots: double parameters take two.
2. Call the host C library function of the same name with converted arguments.
3. Any function that returns a POINTER into one of its arguments (e.g. strchr, strcpy, memcpy) must return the guest address: RET(H2G(result)). Never RET a raw host pointer.
4. A function that returns newly allocated memory must allocate it in guest memory (use gstrdup for strdup).
5. Functions returning float/double use flag IMP_FPRET and RETF(...). Functions returning int/long use RET((uint32_t)...).
6. Output ONLY C code: one HOOK per function, in the order given, no #include, no explanations, no markdown fences.

Example. For these prototypes:
double sqrt(double x);
float fabsf(float x);
char *strpbrk(const char *s, const char *charset);
int strcoll(const char *a, const char *b);
double ldexp(double x, int e);
the correct output is:
HOOK(sqrt, IMP_FPRET) { RETF(sqrt(AD(0))); }
HOOK(fabsf, IMP_FPRET) { RETF(fabsf(AF(0))); }
HOOK(strpbrk, 0) { RET(H2G(strpbrk(S(0), S(1)))); }
HOOK(strcoll, 0) { RET((uint32_t)strcoll(S(0), S(1))); }
HOOK(ldexp, IMP_FPRET) { RETF(ldexp(AD(0), (int)A(2))); }

Now write the bridges for these prototypes:
