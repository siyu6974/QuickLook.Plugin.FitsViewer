/*    
	QuickFits - FITS file preview plugin for QL-win
    Copyright (C) 2021 Siyu Zhang

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301
    USA
*/
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace QuickLook.Plugin.FitsViewer
{
    [StructLayout(LayoutKind.Sequential)]
    public struct ImageDim
    {
        public int nx;
        public int ny;
        public int nc;
        public int depth;
    }


    /// <summary>One card of a FITS header.</summary>
    public class HeaderEntry
    {
        public HeaderEntry(string key, string value, string comment)
        {
            Key = key;
            Value = value;
            Comment = comment;
        }

        public string Key { get; }
        public string Value { get; }
        public string Comment { get; }
    }


    /// <summary>
    ///     A FITS file opened with viewer_core. The plugin and the standalone viewer share this file.
    /// </summary>
    public sealed class FitsFile : IDisposable
    {
        private IntPtr _fits;

        public FitsFile(string path)
        {
            _fits = NativeMethods.Is64 ? NativeMethods.Create64(path) : NativeMethods.Create32(path);
            if (_fits == IntPtr.Zero)
                return;

            OutputDim = NativeMethods.Is64 ? NativeMethods.GetOutputDim64(_fits) : NativeMethods.GetOutputDim32(_fits);
            Header = ReadHeader();
        }

        /// <summary>The size of the rendered image, or 0 x 0 if the file has no image to show.</summary>
        public ImageDim OutputDim { get; }

        public bool HasImage => OutputDim.nx > 0 && OutputDim.ny > 0;

        /// <summary>The header cards in file order. Empty if the file could not be read.</summary>
        public IReadOnlyList<HeaderEntry> Header { get; } = new HeaderEntry[0];

        public void Dispose()
        {
            if (_fits == IntPtr.Zero)
                return;

            if (NativeMethods.Is64)
                NativeMethods.Destroy64(_fits);
            else
                NativeMethods.Destroy32(_fits);
            _fits = IntPtr.Zero;
        }

        /// <summary>Renders the image. Returns null if there is none, or if it cannot be read.</summary>
        public BitmapSource Render()
        {
            if (_fits == IntPtr.Zero || !HasImage)
                return null;

            var stride = OutputDim.nx * OutputDim.nc;
            var pixels = new byte[stride * OutputDim.ny];
            var rendered = NativeMethods.Is64
                ? NativeMethods.GetPixData64(_fits, pixels)
                : NativeMethods.GetPixData32(_fits, pixels);
            if (rendered == 0)
                return null;

            var format = OutputDim.nc == 3 ? PixelFormats.Rgb24 : PixelFormats.Gray8;
            return BitmapSource.Create(OutputDim.nx, OutputDim.ny, 96, 96, format, null, pixels, stride);
        }

        private IReadOnlyList<HeaderEntry> ReadHeader()
        {
            var size = NativeMethods.Is64
                ? NativeMethods.GetHeader64(_fits, null, 0)
                : NativeMethods.GetHeader32(_fits, null, 0);
            var buffer = new byte[size];
            if (NativeMethods.Is64)
                NativeMethods.GetHeader64(_fits, buffer, size);
            else
                NativeMethods.GetHeader32(_fits, buffer, size);

            // Cards end with 0x1e, and 0x1f separates key, value and comment.
            var header = new List<HeaderEntry>();
            foreach (var card in Encoding.UTF8.GetString(buffer).Split(new[] { '\x1e' }, StringSplitOptions.RemoveEmptyEntries))
            {
                var fields = card.Split('\x1f');
                header.Add(new HeaderEntry(fields[0], fields[1], fields[2]));
            }
            return header;
        }


        private static class NativeMethods
        {
            public static readonly bool Is64 = Environment.Is64BitProcess;

            [DllImport("viewer_core.dll", EntryPoint = "FitsImageCreate", CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
            public static extern IntPtr Create64(string path);

            [DllImport("viewer_core.dll", EntryPoint = "FitsImageGetOutputDim", CallingConvention = CallingConvention.Cdecl)]
            public static extern ImageDim GetOutputDim64(IntPtr fits);

            [DllImport("viewer_core.dll", EntryPoint = "FitsImageGetPixData", CallingConvention = CallingConvention.Cdecl)]
            public static extern int GetPixData64(IntPtr fits, [Out] byte[] data);

            [DllImport("viewer_core.dll", EntryPoint = "FitsImageGetHeader", CallingConvention = CallingConvention.Cdecl)]
            public static extern int GetHeader64(IntPtr fits, [Out] byte[] buffer, int bufferSize);

            [DllImport("viewer_core.dll", EntryPoint = "FitsImageDestroy", CallingConvention = CallingConvention.Cdecl)]
            public static extern void Destroy64(IntPtr fits);


            [DllImport("viewer_core32.dll", EntryPoint = "FitsImageCreate", CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
            public static extern IntPtr Create32(string path);

            [DllImport("viewer_core32.dll", EntryPoint = "FitsImageGetOutputDim", CallingConvention = CallingConvention.Cdecl)]
            public static extern ImageDim GetOutputDim32(IntPtr fits);

            [DllImport("viewer_core32.dll", EntryPoint = "FitsImageGetPixData", CallingConvention = CallingConvention.Cdecl)]
            public static extern int GetPixData32(IntPtr fits, [Out] byte[] data);

            [DllImport("viewer_core32.dll", EntryPoint = "FitsImageGetHeader", CallingConvention = CallingConvention.Cdecl)]
            public static extern int GetHeader32(IntPtr fits, [Out] byte[] buffer, int bufferSize);

            [DllImport("viewer_core32.dll", EntryPoint = "FitsImageDestroy", CallingConvention = CallingConvention.Cdecl)]
            public static extern void Destroy32(IntPtr fits);
        }
    }
}
