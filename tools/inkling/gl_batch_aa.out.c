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
