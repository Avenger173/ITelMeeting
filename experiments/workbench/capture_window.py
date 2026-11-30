import argparse
import ctypes
from ctypes import wintypes
from pathlib import Path
from PIL import Image


class BitmapHeader(ctypes.Structure):
    _fields_ = [('size',wintypes.DWORD),('width',wintypes.LONG),('height',wintypes.LONG),
                ('planes',wintypes.WORD),('bits',wintypes.WORD),('compression',wintypes.DWORD),
                ('image_size',wintypes.DWORD),('x_resolution',wintypes.LONG),('y_resolution',wintypes.LONG),
                ('colors',wintypes.DWORD),('important',wintypes.DWORD)]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--handle',type=int,required=True)
    parser.add_argument('--output',required=True)
    args = parser.parse_args()
    user, graphics = ctypes.windll.user32, ctypes.windll.gdi32
    user.SetProcessDPIAware()
    user.GetWindowDC.argtypes = [wintypes.HWND]
    user.GetWindowDC.restype = wintypes.HDC
    user.ReleaseDC.argtypes = [wintypes.HWND,wintypes.HDC]
    user.PrintWindow.argtypes = [wintypes.HWND,wintypes.HDC,wintypes.UINT]
    graphics.CreateCompatibleDC.argtypes = [wintypes.HDC]
    graphics.CreateCompatibleDC.restype = wintypes.HDC
    graphics.CreateCompatibleBitmap.argtypes = [wintypes.HDC,ctypes.c_int,ctypes.c_int]
    graphics.CreateCompatibleBitmap.restype = wintypes.HBITMAP
    graphics.SelectObject.argtypes = [wintypes.HDC,wintypes.HANDLE]
    graphics.SelectObject.restype = wintypes.HANDLE
    graphics.GetDIBits.argtypes = [wintypes.HDC,wintypes.HBITMAP,wintypes.UINT,wintypes.UINT,ctypes.c_void_p,ctypes.c_void_p,wintypes.UINT]
    graphics.DeleteObject.argtypes = [wintypes.HANDLE]
    graphics.DeleteDC.argtypes = [wintypes.HDC]
    rectangle = wintypes.RECT()
    if not user.GetWindowRect(args.handle,ctypes.byref(rectangle)): raise RuntimeError('Window not found')
    width,height = rectangle.right-rectangle.left,rectangle.bottom-rectangle.top
    display = user.GetWindowDC(args.handle)
    memory = graphics.CreateCompatibleDC(display)
    bitmap = graphics.CreateCompatibleBitmap(display,width,height)
    previous = graphics.SelectObject(memory,bitmap)
    try:
        if not user.PrintWindow(args.handle,memory,2): raise RuntimeError('Window capture failed')
        header = BitmapHeader(ctypes.sizeof(BitmapHeader),width,-height,1,32,0,width*height*4,0,0,0,0)
        pixels = ctypes.create_string_buffer(width*height*4)
        if graphics.GetDIBits(memory,bitmap,0,height,pixels,ctypes.byref(header),0) != height: raise RuntimeError('Bitmap read failed')
        output = Path(args.output)
        output.parent.mkdir(parents=True,exist_ok=True)
        Image.frombuffer('RGB',(width,height),pixels.raw,'raw','BGRX',0,1).save(output)
    finally:
        graphics.SelectObject(memory,previous)
        graphics.DeleteObject(bitmap)
        graphics.DeleteDC(memory)
        user.ReleaseDC(args.handle,display)


if __name__ == '__main__':
    main()
