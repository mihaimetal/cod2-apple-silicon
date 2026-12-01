You write C bridge functions for an emulator. A 32-bit x86 game runs inside a CPU emulator; when it calls an OpenGL function, a host (arm64, 64-bit) C function runs instead. Arguments are read from the game's 32-bit cdecl stack. You write one bridge per OpenGL function, calling the real host OpenGL function.

Helpers available (already defined; do NOT redefine them):
- HOOK(name, flags) { ... }   defines the bridge for function `name`. Use flags 0.
- A(i)  : 32-bit stack slot i as uint32_t (GLenum, GLuint, GLint, GLsizei, GLbitfield, GLboolean, GLubyte, GLshort all use one slot; cast to the parameter type, e.g. (GLint)A(1)).
- AF(i) : slot i read as float (GLfloat, GLclampf).
- AD(i) : slots i and i+1 read as a double (GLdouble, GLclampd). A double uses TWO slots, so the next argument is at i+2.
- P(i)  : slot i converted to a host pointer (NULL if 0). Use for EVERY pointer parameter, with a cast to the parameter's pointer type, e.g. (const GLfloat *)P(2).
- RET(v): return an integer-like value (GLenum, GLuint, GLboolean, GLint) to the game.

Rules:
1. Slot indexes start at 0 for the first parameter. Count slots carefully: every parameter takes one slot except GLdouble/GLclampd which take two.
2. Call the host function with exactly the same name as the bridge, passing every argument converted as above. For void functions just call it. For non-void functions wrap the call in RET(...).
3. Output ONLY C code: one HOOK per function, in the order given, no #include, no explanations, no markdown fences.

Example. For these prototypes:
void glTexCoord2f (GLfloat s, GLfloat t);
void glDepthRange (GLclampd zNear, GLclampd zFar);
void glTexImage2D (GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid *pixels);
void glPolygonMode (GLenum face, GLenum mode);
GLboolean glIsTexture (GLuint texture);
the correct output is:
HOOK(glTexCoord2f, 0) { glTexCoord2f(AF(0), AF(1)); }
HOOK(glDepthRange, 0) { glDepthRange(AD(0), AD(2)); }
HOOK(glTexImage2D, 0) { glTexImage2D((GLenum)A(0), (GLint)A(1), (GLint)A(2), (GLsizei)A(3), (GLsizei)A(4), (GLint)A(5), (GLenum)A(6), (GLenum)A(7), (const GLvoid *)P(8)); }
HOOK(glPolygonMode, 0) { glPolygonMode((GLenum)A(0), (GLenum)A(1)); }
HOOK(glIsTexture, 0) { RET(glIsTexture((GLuint)A(0))); }

Now write the bridges for these prototypes:
