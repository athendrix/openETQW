// SPDX-License-Identifier: GPL-3.0-or-later
//
// OpenGL calls that do nothing. The renderer still holds its OpenGL path, which links to
// these by name; a ROM only ever draws through vh_vulkan.cpp (vh_glimp.cpp refuses to
// start otherwise).

#include <GL/gl.h>

extern "C" {

void glAlphaFunc( GLenum func, GLclampf ref ) { }
void glBegin( GLenum mode ) { }
void glBindTexture( GLenum target, GLuint texture ) { }
void glBlendFunc( GLenum sfactor, GLenum dfactor ) { }
void glClear( GLbitfield mask ) { }
void glClearColor( GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha ) { }
void glClearDepth( GLclampd depth ) { }
void glClearStencil( GLint s ) { }
void glColor3f( GLfloat red, GLfloat green, GLfloat blue ) { }
void glColor4f( GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha ) { }
void glColor4ub( GLubyte red, GLubyte green, GLubyte blue, GLubyte alpha ) { }
void glColorMask( GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha ) { }
void glCopyTexSubImage2D( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height ) { }
void glCullFace( GLenum mode ) { }
void glDeleteTextures( GLsizei n, const GLuint *textures ) { }
void glDepthFunc( GLenum func ) { }
void glDepthMask( GLboolean flag ) { }
void glDepthRange( GLclampd near_val, GLclampd far_val ) { }
void glDisable( GLenum cap ) { }
void glDisableClientState( GLenum cap ) { }
void glDrawElements( GLenum mode, GLsizei count, GLenum type, const GLvoid *indices ) { }
void glEnable( GLenum cap ) { }
void glEnableClientState( GLenum cap ) { }
void glEnd( void ) { }
void glFinish( void ) { }
void glFlush( void ) { }
void glGenTextures( GLsizei n, GLuint *textures ) { }
GLenum glGetError( void ) { return 0; }
void glGetFloatv( GLenum pname, GLfloat *params ) { }
void glGetIntegerv( GLenum pname, GLint *params ) { }
const GLubyte * glGetString( GLenum name ) { return (const GLubyte*)""; }
void glLineWidth( GLfloat width ) { }
void glLoadIdentity( void ) { }
void glLoadMatrixf( const GLfloat *m ) { }
void glMatrixMode( GLenum mode ) { }
void glMultMatrixf( const GLfloat *m ) { }
void glNormal3fv( const GLfloat *v ) { }
void glOrtho( GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble near_val, GLdouble far_val ) { }
void glPixelStorei( GLenum pname, GLint param ) { }
void glPointSize( GLfloat size ) { }
void glPolygonMode( GLenum face, GLenum mode ) { }
void glPolygonOffset( GLfloat factor, GLfloat units ) { }
void glPopAttrib( void ) { }
void glPopMatrix( void ) { }
void glPushAttrib( GLbitfield mask ) { }
void glPushMatrix( void ) { }
void glReadBuffer( GLenum mode ) { }
void glReadPixels( GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *pixels ) { }
void glScissor( GLint x, GLint y, GLsizei width, GLsizei height ) { }
void glShadeModel( GLenum mode ) { }
void glStencilFunc( GLenum func, GLint ref, GLuint mask ) { }
void glStencilMask( GLuint mask ) { }
void glStencilOp( GLenum fail, GLenum zfail, GLenum zpass ) { }
void glTexCoord2f( GLfloat s, GLfloat t ) { }
void glTexCoord2fv( const GLfloat *v ) { }
void glTexEnvi( GLenum target, GLenum pname, GLint param ) { }
void glTexGenf( GLenum coord, GLenum pname, GLfloat param ) { }
void glTexImage2D( GLenum target, GLint level, GLint internalFormat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid *pixels ) { }
void glTexParameterf( GLenum target, GLenum pname, GLfloat param ) { }
void glTexParameteri( GLenum target, GLenum pname, GLint param ) { }
void glTexSubImage2D( GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid *pixels ) { }
void glVertex2f( GLfloat x, GLfloat y ) { }
void glVertex3f( GLfloat x, GLfloat y, GLfloat z ) { }
void glVertex3fv( const GLfloat *v ) { }
void glVertexPointer( GLint size, GLenum type, GLsizei stride, const GLvoid *ptr ) { }
void glViewport( GLint x, GLint y, GLsizei width, GLsizei height ) { }

} // extern "C"
