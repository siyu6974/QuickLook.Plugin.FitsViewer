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
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using QuickLook.Common.Plugin;
using QuickLook.Plugin.ImageViewer;

namespace QuickLook.Plugin.FitsViewer
{
    public class Plugin : IViewer
    {
        // .fz is the extension fpack gives compressed files, as in image.fits.fz
        private static readonly string[] Extensions = { ".fits", ".fit", ".fts", ".fz" };

        private FitsFile _fits;
        private ImagePanel _ip;

        public int Priority => 0;

        public void Init()
        {
        }

        public bool CanHandle(string path)
        {
            return !Directory.Exists(path) &&
                Extensions.Any(extension => path.EndsWith(extension, StringComparison.OrdinalIgnoreCase));
        }


        public void Prepare(string path, ContextObject context)
        {
            _fits = new FitsFile(path);

            if (_fits.HasImage)
                context.SetPreferredSizeFit(new Size(_fits.OutputDim.nx, _fits.OutputDim.ny), 0.8);
            else
                context.PreferredSize = new Size(800, 600);
        }


        public void View(string path, ContextObject context)
        {
            context.Title = $"{Path.GetFileName(path)}";

            var image = _fits.Render();
            if (image != null)
            {
                _ip = new ImagePanel(context, _fits.Header);
                context.ViewerContent = _ip;
                _ip.Source = image;
            }
            else
            {
                context.ViewerContent = CreateTextView(_fits);
            }

            // Lets go of the file, so that it can be deleted while it is shown.
            _fits.Dispose();

            context.IsBusy = false;
        }

        public void Cleanup()
        {
            _fits?.Dispose();
            _fits = null;

            _ip?.Dispose();
            _ip = null;
        }


        // For a file whose image cannot be shown: says so, and lists the header.
        private static UIElement CreateTextView(FitsFile fits)
        {
            string message;
            if (fits.HasImage)
                message = "The image in this file cannot be read.";
            else if (fits.Header.Count > 0)
                message = "This file has no image to show, or is not complete.";
            else
                message = "This file cannot be read as FITS.";

            var cards = fits.Header.Select(card =>
                card.Key + (card.Value == "" ? "" : " = " + card.Value) + (card.Comment == "" ? "" : "  / " + card.Comment));

            var text = new TextBlock
            {
                Text = message + Environment.NewLine + Environment.NewLine + string.Join(Environment.NewLine, cards),
                Margin = new Thickness(20),
                TextWrapping = TextWrapping.Wrap
            };
            text.SetResourceReference(TextBlock.ForegroundProperty, "WindowTextForeground");
            return new ScrollViewer { Content = text, VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
        }
    }
}
