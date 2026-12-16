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
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using QuickLook.Common.Plugin;
using QuickLook.Plugin.FitsViewer;
using QuickLook.Plugin.ImageViewer;

namespace StandaloneViewer
{
    /// <summary>
    /// Interaction logic for MainWindow.xaml
    /// </summary>
    public partial class MainWindow : Window
    {
        public MainWindow()
        {
            InitializeComponent();

            // Shows the files named on the command line, one tab each.
            var paths = Environment.GetCommandLineArgs().Skip(1).DefaultIfEmpty(@"..\..\..\fits_resource\268cNINA.fits");
            foreach (var path in paths)
            {
                using (var fits = new FitsFile(path))
                {
                    var panel = new ImagePanel(new ContextObject(), fits.Header) { Source = fits.Render() };
                    MainTab.Items.Add(new TabItem { Header = System.IO.Path.GetFileName(path), Content = panel });
                }
            }
        }
    }
}
