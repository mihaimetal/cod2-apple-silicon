// OpenGL bridges: game (i386 guest) -> host OpenGL.  Drafted by Inkling-2-Mini, verified by tools in tools/inkling/check_gl.py.
#define GL_SILENCE_DEPRECATION 1
#define GL_GLEXT_PROTOTYPES 1
#include "emu.h"
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
// ARB/EXT/APPLE/NV entry points not declared by the current SDK headers
void glActiveTextureARB(GLenum texture);
void glBindProgramARB(GLenum target, GLuint program);
void glBindVertexArrayAPPLE(GLuint array);
void glBlendEquationEXT(GLenum mode);
void glBlendFuncSeparateEXT(GLenum, GLenum, GLenum, GLenum);
void glCombinerParameterfvNV(GLenum pname, const GLfloat *params);
void glCombinerStageParameterfvNV(GLenum stage, GLenum pname, const GLfloat *params);
void glCompressedTexImage3DARB(GLenum, GLint, GLenum, GLsizei, GLsizei, GLsizei, GLint, GLsizei, const GLvoid *);
void glGenFencesAPPLE(GLsizei n, GLuint *fences);
void glPointParameterfARB(GLenum pname, GLfloat param);

HOOK(glTestFenceAPPLE, 0) { RET(glTestFenceAPPLE((GLuint)A(0))); }
HOOK(glGetError, 0) { RET(glGetError()); }
HOOK(glActiveTextureARB, 0) { glActiveTextureARB((GLenum)A(0)); }
HOOK(glAlphaFunc, 0) { glAlphaFunc((GLenum)A(0), AF(1)); }
HOOK(glBegin, 0) { glBegin((GLenum)A(0)); }
HOOK(glBindProgramARB, 0) { glBindProgramARB((GLenum)A(0), (GLuint)A(1)); }
HOOK(glBindTexture, 0) { glBindTexture((GLenum)A(0), (GLuint)A(1)); }
HOOK(glBindVertexArrayAPPLE, 0) { glBindVertexArrayAPPLE((GLuint)A(0)); }
HOOK(glBlendEquationEXT, 0) { glBlendEquationEXT((GLenum)A(0)); }
HOOK(glBlendFunc, 0) { glBlendFunc((GLenum)A(0), (GLenum)A(1)); }
HOOK(glBlendFuncSeparateEXT, 0) { glBlendFuncSeparateEXT((GLenum)A(0), (GLenum)A(1), (GLenum)A(2), (GLenum)A(3)); }
HOOK(glClear, 0) { glClear((GLbitfield)A(0)); }
HOOK(glClearColor, 0) { glClearColor(AF(0), AF(1), AF(2), AF(3)); }
HOOK(glClearDepth, 0) { glClearDepth(AD(0)); }
HOOK(glClearStencil, 0) { glClearStencil((GLint)A(0)); }
HOOK(glClientActiveTextureARB, 0) { glClientActiveTextureARB((GLenum)A(0)); }
HOOK(glClipPlane, 0) { glClipPlane((GLenum)A(0), (const GLdouble *)P(1)); }
HOOK(glColor4f, 0) { glColor4f(AF(0), AF(1), AF(2), AF(3)); }
HOOK(glColorMask, 0) { glColorMask((GLboolean)A(0), (GLboolean)A(1), (GLboolean)A(2), (GLboolean)A(3)); }
HOOK(glColorMaterial, 0) { glColorMaterial((GLenum)A(0), (GLenum)A(1)); }
HOOK(glColorPointer, 0) { glColorPointer((GLint)A(0), (GLenum)A(1), (GLsizei)A(2), (const GLvoid *)P(3)); }
HOOK(glCombinerParameterfvNV, 0) { glCombinerParameterfvNV((GLenum)A(0), (const GLfloat *)P(1)); }
HOOK(glCombinerStageParameterfvNV, 0) { glCombinerStageParameterfvNV((GLenum)A(0), (GLenum)A(1), (const GLfloat *)P(2)); }
HOOK(glCompressedTexImage2DARB, 0) { glCompressedTexImage2DARB((GLenum)A(0), (GLint)A(1), (GLenum)A(2), (GLsizei)A(3), (GLsizei)A(4), (GLint)A(5), (GLsizei)A(6), (const GLvoid *)P(7)); }
HOOK(glCompressedTexImage3DARB, 0) { glCompressedTexImage3DARB((GLenum)A(0), (GLint)A(1), (GLenum)A(2), (GLsizei)A(3), (GLsizei)A(4), (GLsizei)A(5), (GLint)A(6), (GLsizei)A(7), (const GLvoid *)P(8)); }
HOOK(glCompressedTexSubImage2D, 0) { glCompressedTexSubImage2D((GLenum)A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), (GLsizei)A(4), (GLsizei)A(5), (GLenum)A(6), (GLsizei)A(7), (const GLvoid *)P(8)); }
HOOK(glCompressedTexSubImage3D, 0) { glCompressedTexSubImage3D((GLenum)A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), (GLint)A(4), (GLsizei)A(5), (GLsizei)A(6), (GLsizei)A(7), (GLenum)A(8), (GLsizei)A(9), (const GLvoid *)P(10)); }
HOOK(glCopyTexSubImage2D, 0) { glCopyTexSubImage2D((GLenum)A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), (GLint)A(4), (GLint)A(5), (GLsizei)A(6), (GLsizei)A(7)); }
HOOK(glDeleteFencesAPPLE, 0) { glDeleteFencesAPPLE((GLsizei)A(0), (const GLuint *)P(1)); }
HOOK(glDeleteProgramsARB, 0) { glDeleteProgramsARB((GLsizei)A(0), (const GLuint *)P(1)); }
HOOK(glDeleteTextures, 0) { glDeleteTextures((GLsizei)A(0), (const GLuint *)P(1)); }
HOOK(glDeleteVertexArraysAPPLE, 0) { glDeleteVertexArraysAPPLE((GLsizei)A(0), (const GLuint *)P(1)); }
HOOK(glDepthFunc, 0) { glDepthFunc((GLenum)A(0)); }
HOOK(glDepthMask, 0) { glDepthMask((GLboolean)A(0)); }
HOOK(glDepthRange, 0) { glDepthRange(AD(0), AD(2)); }
HOOK(glDisable, 0) { glDisable((GLenum)A(0)); }
HOOK(glDisableClientState, 0) { glDisableClientState((GLenum)A(0)); }
HOOK(glDisableVertexAttribArrayARB, 0) { glDisableVertexAttribArrayARB((GLuint)A(0)); }
HOOK(glDrawBuffer, 0) { glDrawBuffer((GLenum)A(0)); }
HOOK(glDrawRangeElements, 0) { glDrawRangeElements((GLenum)A(0), (GLuint)A(1), (GLuint)A(2), (GLsizei)A(3), (GLenum)A(4), (const GLvoid *)P(5)); }
HOOK(glEnable, 0) { glEnable((GLenum)A(0)); }
HOOK(glEnableClientState, 0) { glEnableClientState((GLenum)A(0)); }
HOOK(glEnableVertexAttribArrayARB, 0) { glEnableVertexAttribArrayARB((GLuint)A(0)); }
HOOK(glEnd, 0) { glEnd(); }
HOOK(glFinish, 0) { glFinish(); }
HOOK(glFinishFenceAPPLE, 0) { glFinishFenceAPPLE((GLuint)A(0)); }
HOOK(glFlushVertexArrayRangeAPPLE, 0) { glFlushVertexArrayRangeAPPLE((GLsizei)A(0), (const GLvoid *)P(1)); }
HOOK(glFogf, 0) { glFogf((GLenum)A(0), AF(1)); }
HOOK(glFogfv, 0) { glFogfv((GLenum)A(0), (const GLfloat *)P(1)); }
HOOK(glFogi, 0) { glFogi((GLenum)A(0), (GLint)A(1)); }
HOOK(glFrontFace, 0) { glFrontFace((GLenum)A(0)); }
HOOK(glGenFencesAPPLE, 0) { glGenFencesAPPLE((GLsizei)A(0), (GLuint *)P(1)); }
HOOK(glGenProgramsARB, 0) { glGenProgramsARB((GLsizei)A(0), (GLuint *)P(1)); }
HOOK(glGenTextures, 0) { glGenTextures((GLsizei)A(0), (GLuint *)P(1)); }
HOOK(glGenVertexArraysAPPLE, 0) { glGenVertexArraysAPPLE((GLsizei)A(0), (GLuint *)P(1)); }
HOOK(glGetFloatv, 0) { glGetFloatv((GLenum)A(0), (GLfloat *)P(1)); }
HOOK(glGetIntegerv, 0) { glGetIntegerv((GLenum)A(0), (GLint *)P(1)); }
HOOK(glGetProgramivARB, 0) { glGetProgramivARB((GLenum)A(0), (GLenum)A(1), (GLint *)P(2)); }
HOOK(glHint, 0) { glHint((GLenum)A(0), (GLenum)A(1)); }
HOOK(glLightf, 0) { glLightf((GLenum)A(0), (GLenum)A(1), AF(2)); }
HOOK(glLightfv, 0) { glLightfv((GLenum)A(0), (GLenum)A(1), (const GLfloat *)P(2)); }
HOOK(glLightModelfv, 0) { glLightModelfv((GLenum)A(0), (const GLfloat *)P(1)); }
HOOK(glLightModeli, 0) { glLightModeli((GLenum)A(0), (GLint)A(1)); }
HOOK(glLoadIdentity, 0) { glLoadIdentity(); }
HOOK(glLoadMatrixf, 0) { glLoadMatrixf((const GLfloat *)P(0)); }
HOOK(glMaterialf, 0) { glMaterialf((GLenum)A(0), (GLenum)A(1), AF(2)); }
HOOK(glMaterialfv, 0) { glMaterialfv((GLenum)A(0), (GLenum)A(1), (const GLfloat *)P(2)); }
HOOK(glMatrixMode, 0) { glMatrixMode((GLenum)A(0)); }
HOOK(glNormalPointer, 0) { glNormalPointer((GLenum)A(0), (GLsizei)A(1), (const GLvoid *)P(2)); }
HOOK(glPixelStorei, 0) { glPixelStorei((GLenum)A(0), (GLint)A(1)); }
HOOK(glPointParameterfARB, 0) { glPointParameterfARB((GLenum)A(0), AF(1)); }
HOOK(glPointParameterfvARB, 0) { glPointParameterfvARB((GLenum)A(0), (const GLfloat *)P(1)); }
HOOK(glPointSize, 0) { glPointSize(AF(0)); }
HOOK(glPolygonMode, 0) { glPolygonMode((GLenum)A(0), (GLenum)A(1)); }
HOOK(glPolygonOffset, 0) { glPolygonOffset(AF(0), AF(1)); }
HOOK(glPopAttrib, 0) { glPopAttrib(); }
HOOK(glPopClientAttrib, 0) { glPopClientAttrib(); }
HOOK(glPopMatrix, 0) { glPopMatrix(); }
HOOK(glProgramEnvParameter4fvARB, 0) { glProgramEnvParameter4fvARB((GLenum)A(0), (GLuint)A(1), (const GLfloat *)P(2)); }
HOOK(glProgramStringARB, 0) { glProgramStringARB((GLenum)A(0), (GLenum)A(1), (GLsizei)A(2), (const GLvoid *)P(3)); }
HOOK(glPushAttrib, 0) { glPushAttrib((GLbitfield)A(0)); }
HOOK(glPushClientAttrib, 0) { glPushClientAttrib((GLbitfield)A(0)); }
HOOK(glPushMatrix, 0) { glPushMatrix(); }
HOOK(glReadBuffer, 0) { glReadBuffer((GLenum)A(0)); }
HOOK(glReadPixels, 0) { glReadPixels((GLint)A(0), (GLint)A(1), (GLsizei)A(2), (GLsizei)A(3), (GLenum)A(4), (GLenum)A(5), (GLvoid *)P(6)); }
HOOK(glScalef, 0) { glScalef(AF(0), AF(1), AF(2)); }
HOOK(glScissor, 0) { glScissor((GLint)A(0), (GLint)A(1), (GLsizei)A(2), (GLsizei)A(3)); }
HOOK(glSetFenceAPPLE, 0) { glSetFenceAPPLE((GLuint)A(0)); }
HOOK(glShadeModel, 0) { glShadeModel((GLenum)A(0)); }
HOOK(glStencilFunc, 0) { glStencilFunc((GLenum)A(0), (GLint)A(1), (GLuint)A(2)); }
HOOK(glStencilMask, 0) { glStencilMask((GLuint)A(0)); }
HOOK(glStencilOp, 0) { glStencilOp((GLenum)A(0), (GLenum)A(1), (GLenum)A(2)); }
HOOK(glTexCoord2f, 0) { glTexCoord2f(AF(0), AF(1)); }
HOOK(glTexCoordPointer, 0) { glTexCoordPointer((GLint)A(0), (GLenum)A(1), (GLsizei)A(2), (const GLvoid *)P(3)); }
HOOK(glTexEnvf, 0) { glTexEnvf((GLenum)A(0), (GLenum)A(1), AF(2)); }
HOOK(glTexEnvfv, 0) { glTexEnvfv((GLenum)A(0), (GLenum)A(1), (const GLfloat *)P(2)); }
HOOK(glTexEnvi, 0) { glTexEnvi((GLenum)A(0), (GLenum)A(1), (GLint)A(2)); }
HOOK(glTexGenfv, 0) { glTexGenfv((GLenum)A(0), (GLenum)A(1), (const GLfloat *)P(2)); }
HOOK(glTexGeni, 0) { glTexGeni((GLenum)A(0), (GLenum)A(1), (GLint)A(2)); }
HOOK(glTexImage2D, 0) { glTexImage2D((GLenum)A(0), (GLint)A(1), (GLint)A(2), (GLsizei)A(3), (GLsizei)A(4), (GLint)A(5), (GLenum)A(6), (GLenum)A(7), (const GLvoid *)P(8)); }
HOOK(glTexImage3D, 0) { glTexImage3D((GLenum)A(0), (GLint)A(1), (GLint)A(2), (GLsizei)A(3), (GLsizei)A(4), (GLsizei)A(5), (GLint)A(6), (GLenum)A(7), (GLenum)A(8), (const GLvoid *)P(9)); }
HOOK(glTexParameterf, 0) { glTexParameterf((GLenum)A(0), (GLenum)A(1), AF(2)); }
HOOK(glTexParameterfv, 0) { glTexParameterfv((GLenum)A(0), (GLenum)A(1), (const GLfloat *)P(2)); }
HOOK(glTexParameteri, 0) { glTexParameteri((GLenum)A(0), (GLenum)A(1), (GLint)A(2)); }
HOOK(glTexSubImage2D, 0) { glTexSubImage2D((GLenum)A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), (GLsizei)A(4), (GLsizei)A(5), (GLenum)A(6), (GLenum)A(7), (const GLvoid *)P(8)); }
HOOK(glTexSubImage3D, 0) { glTexSubImage3D((GLenum)A(0), (GLint)A(1), (GLint)A(2), (GLint)A(3), (GLint)A(4), (GLsizei)A(5), (GLsizei)A(6), (GLsizei)A(7), (GLenum)A(8), (GLenum)A(9), (const GLvoid *)P(10)); }
HOOK(glVertex2f, 0) { glVertex2f(AF(0), AF(1)); }
HOOK(glVertex3f, 0) { glVertex3f(AF(0), AF(1), AF(2)); }
HOOK(glVertexArrayParameteriAPPLE, 0) { glVertexArrayParameteriAPPLE((GLenum)A(0), (GLint)A(1)); }
HOOK(glVertexArrayRangeAPPLE, 0) { glVertexArrayRangeAPPLE((GLsizei)A(0), (GLvoid *)P(1)); }
HOOK(glVertexAttribPointerARB, 0) { glVertexAttribPointerARB((GLuint)A(0), (GLint)A(1), (GLenum)A(2), (GLboolean)A(3), (GLsizei)A(4), (const GLvoid *)P(5)); }
HOOK(glVertexPointer, 0) { glVertexPointer((GLint)A(0), (GLenum)A(1), (GLsizei)A(2), (const GLvoid *)P(3)); }
HOOK(glViewport, 0) { glViewport((GLint)A(0), (GLint)A(1), (GLsizei)A(2), (GLsizei)A(3)); }
