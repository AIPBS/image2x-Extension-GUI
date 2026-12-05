/*
    Copyright (C) 2021  Aaron Feng

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU Affero General Public License as published
    by the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Affero General Public License for more details.

    You should have received a copy of the GNU Affero General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

    My Github homepage: https://github.com/AaronFeng753
*/

/*
 * RIFE v4.x Frame Interpolation Engine
 *
 * v4.x uses a flownet-only architecture (flownet.bin + flownet.param),
 * unlike pre-v4 models which use contextnet + flownet + fusionnet.
 *
 * Supported versions: v4, v4.6, v4.13-lite, v4.14, v4.15-lite,
 *                     v4.17, v4.17-lite, v4.22-lite, v4.26, v4.26-large
 *
 * Engine folder:  "rife-ncnn-vulkan"
 * Executable:     "rife-ncnn-vulkan"
 * Command:        -i <input_dir> -o <output_dir> -m <model_dir> -g <gpu> -j <threads>
 */

/*
    Copyright (C) 2026  AIPEAC

    This file is part of Waifu2x-Extension-GUI Reconstructed.

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU Affero General Public License as published
    by the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.


    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Affero General Public License for more details.

    You should have received a copy of the GNU Affero General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

    Based on the original Waifu2x-Extension-GUI by Aaron Feng:
    https://github.com/AaronFeng753/Waifu2x-Extension-GUI
*/

/*
    RIFE v4.x frame interpolation runs in the Rust backend.
*/
