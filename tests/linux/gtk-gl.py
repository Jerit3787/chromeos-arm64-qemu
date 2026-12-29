# gtk-gl.py: in the Linux environment: how long until a GTK window shows its first OpenGL picture (Mesa and LLVM have to load), and pictures/s after that
import time; t0=time.time()
from ctypes import *
g=CDLL('libgtk-3.so.0'); o=CDLL('libgobject-2.0.so.0'); l=CDLL('libglib-2.0.so.0')
for f in (g.gtk_window_new,g.gtk_gl_area_new): f.restype=c_void_p
g.gtk_init(None,None); w=c_void_p(g.gtk_window_new(0)); a=c_void_p(g.gtk_gl_area_new()); t1=time.time(); n=[0,0,0]
R=CFUNCTYPE(c_int,c_void_p,c_void_p,c_void_p); T=CFUNCTYPE(c_int,c_void_p)
def q(_): g.gtk_gl_area_queue_render(a); return 0
q=T(q)
def r(x,c,d):
    now=time.time(); n[1]=n[1] or now; n[0]+=1; n[2]=now; l.g_idle_add(q,None); return 1
r=R(r); o.g_signal_connect_data(a,b'render',r,None,None,0); g.gtk_window_set_default_size(w,500,300); g.gtk_container_add(w,a); g.gtk_widget_show_all(w)
def e(_): g.gtk_main_quit(); return 0
e=T(e); l.g_timeout_add(6000,e,None); g.gtk_main()
print('gtk loaded %.2f s, first OpenGL picture %.2f s, then %.0f pictures/s' % (t1-t0, n[1]-t0 if n[0] else -1, (n[0]-1)/max(n[2]-n[1],.01)))
