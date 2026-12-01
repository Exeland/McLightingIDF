#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# pip install css-html-js-minify
# Created by: xdavidhu

import os
import gzip
import argparse
import binascii
from pathlib import Path, PurePath
from css_html_js_minify import process_single_html_file, process_single_js_file, process_single_css_file, html_minify, js_minify, css_minify

TYPEDEF_PAGE = "typedef struct {\n  char*        page;\n  int          size;\n} t_page_data;\n\ntypedef struct {\n  const char*  url;\n  int          type;\n  void*        data;\n} t_http_page_url;"

def compress_html_files(html_files, compressed):
    progmem_definitions = ""
    if not os.path.exists(str(compressed)):
        os.mkdir(str(compressed))
    for file in html_files:
        base_file = os.path.basename(str(file))
        original_file = str(file)
        new_file = str(os.path.join(str(compressed), str(base_file)))
        print("[+] Minifying " + base_file + "...")
        process_single_html_file(original_file, output_path=new_file)
        print("[+] Compressing " + base_file + "...")
        f_in = open(new_file, encoding='UTF-8')
        content = f_in.read()
        f_in.close()
        os.remove(new_file)
        with gzip.GzipFile(new_file + ".gz", mode='w') as fo:
            fo.write(content.encode("UTF-8"))
        f_in = open(new_file + ".gz", 'rb')
        content = f_in.read()
        f_in.close()
        array_name = base_file.replace(".", "")
        hex_formatted_content = ""
        hex_content = binascii.hexlify(content)
        hex_content = hex_content.decode("UTF-8")
        hex_content = [hex_content[i:i+2] for i in range(0, len(hex_content), 2)]
        for char in hex_content:
            hex_formatted_content += "0x" + char + ", "
        hex_formatted_content = hex_formatted_content[:-2]
        progmem_definitions += "const char " + array_name + "[] ICACHE_RODATA_ATTR = {" + hex_formatted_content + "};\n"
    
    return progmem_definitions

def compress_png_files(png_files, compressed_png):
    progmem_definitions = ""
    if not os.path.exists(str(compressed_png)):
        os.mkdir(str(compressed_png))   
    for file in png_files:
        base_file = os.path.basename(str(file))
        original_file = str(file)
        new_file = str(os.path.join(str(compressed_png), str(base_file)))
        # print("[+] Minifying " + base_file + "...")
        # process_single_html_file(original_file, output_path=new_file)
        print("[+] Compressing " + base_file + "...")
        f_in = open(original_file, 'rb')
        content = f_in.read()
        f_in.close()
        # # os.remove(new_file)
        with gzip.GzipFile(new_file + ".gz", mode='w') as fo:
            fo.write(content)
        f_in = open(new_file + ".gz", 'rb')
        content = f_in.read()
        f_in.close()
        array_name = base_file.replace(".", "")
        hex_formatted_content = ""
        hex_content = binascii.hexlify(content)
        hex_content = hex_content.decode("UTF-8")
        hex_content = [hex_content[i:i+2] for i in range(0, len(hex_content), 2)]
        for char in hex_content:
            hex_formatted_content += "0x" + char + ", "
        hex_formatted_content = hex_formatted_content[:-2]
        progmem_definitions += "const char " + array_name + "[] ICACHE_RODATA_ATTR = {" + hex_formatted_content + "};\n"
    
    return progmem_definitions

def compress_ico_files(ico_files, compressed_ico):
    progmem_definitions = ""
    if not os.path.exists(str(compressed_ico)):
        os.mkdir(str(compressed_ico))
    for file in ico_files:
        base_file = os.path.basename(str(file))
        original_file = str(file)
        new_file = str(os.path.join(str(compressed_ico), str(base_file)))
        # print("[+] Minifying " + base_file + "...")
        # process_single_html_file(original_file, output_path=new_file)
        print("[+] Compressing " + base_file + "...")
        f_in = open(original_file, 'rb')
        content = f_in.read()
        f_in.close()
        # # os.remove(new_file)
        with gzip.GzipFile(new_file + ".gz", mode='w') as fo:
            fo.write(content)
        f_in = open(new_file + ".gz", 'rb')
        content = f_in.read()
        f_in.close()
        array_name = base_file.replace(".", "")
        hex_formatted_content = ""
        hex_content = binascii.hexlify(content)
        hex_content = hex_content.decode("UTF-8")
        hex_content = [hex_content[i:i+2] for i in range(0, len(hex_content), 2)]
        for char in hex_content:
            hex_formatted_content += "0x" + char + ", "
        hex_formatted_content = hex_formatted_content[:-2]
        progmem_definitions += "const char " + array_name + "[] ICACHE_RODATA_ATTR = {" + hex_formatted_content + "};\n"

    return progmem_definitions

def compress_css_files(css_files, compressed):
    progmem_definitions = ""
    if not os.path.exists(str(compressed)):
        os.mkdir(str(compressed))
    for file in css_files:
        base_file = os.path.basename(str(file))
        original_file = str(file)
        new_file = str(os.path.join(str(compressed), str(base_file)))
        print("[+] Minifying " + base_file + "...")
        process_single_css_file(original_file, output_path=new_file)
        print("[+] Compressing " + base_file + "...")
        f_in = open(new_file, encoding='UTF-8')
        content = f_in.read()
        f_in.close()
        os.remove(new_file)
        with gzip.GzipFile(new_file + ".gz", mode='w') as fo:
            fo.write(content.encode("UTF-8"))
        f_in = open(new_file + ".gz", 'rb')
        content = f_in.read()
        f_in.close()
        array_name = base_file.replace(".", "")
        hex_formatted_content = ""
        hex_content = binascii.hexlify(content)
        hex_content = hex_content.decode("UTF-8")
        hex_content = [hex_content[i:i+2] for i in range(0, len(hex_content), 2)]
        for char in hex_content:
            hex_formatted_content += "0x" + char + ", "
        hex_formatted_content = hex_formatted_content[:-2]
        progmem_definitions += "const char " + array_name + "[] ICACHE_RODATA_ATTR = {" + hex_formatted_content + "};\n"
        # copy_files_function += '  if(!LittleFS.exists("/web/' + base_file + '.gz") || force) progmemToSpiffs(' + array_name + ', sizeof(' + array_name + '), "/web/' + base_file + '.gz");\n'
        # webserver_events += 'server.on("/' + base_file + '", HTTP_GET, [](){\n  sendProgmem(' + array_name + ', sizeof(' + array_name + '), W_CSS);\n});\n'

    return progmem_definitions

def compress_js_files(js_files, compressed):
    progmem_definitions = ""
    
    if not os.path.exists(str(compressed)):
        os.mkdir(str(compressed))
    for file in js_files:
        q = PurePath('js')
        compressed_js = compressed / q
        if not os.path.exists(str(compressed_js)):
            os.mkdir(str(compressed_js))
        base_file = os.path.basename(str(file))
        original_file = str(file)
        new_file = str(os.path.join(str(compressed_js), str(base_file)))
        #print("[+] Minifying " + base_file + "...")
        process_single_js_file(original_file, output_path=new_file)
        print("[+] Compressing " + base_file + "...")
        f_in = open(original_file, encoding='UTF-8')
        content = f_in.read()
        f_in.close()
        os.remove(new_file)
        with gzip.GzipFile(new_file + ".gz", mode='w') as fo:
            fo.write(content.encode("UTF-8"))
        f_in = open(new_file + ".gz", 'rb')
        content = f_in.read()
        f_in.close()
        array_name = base_file.replace(".", "")
        hex_formatted_content = ""
        hex_content = binascii.hexlify(content)
        hex_content = hex_content.decode("UTF-8")
        hex_content = [hex_content[i:i+2] for i in range(0, len(hex_content), 2)]
        for char in hex_content:
            hex_formatted_content += "0x" + char + ", "
        hex_formatted_content = hex_formatted_content[:-2]
        progmem_definitions += "const char " + array_name + "[] ICACHE_RODATA_ATTR = {" + hex_formatted_content + "};\n"
        # copy_files_function += '  if(!LittleFS.exists("/web/js/' + base_file + '.gz") || force) progmemToSpiffs(' + array_name + ', sizeof(' + array_name + '), "/web/js/' + base_file + '.gz");\n'
        # webserver_events += 'server.on("/js/' + base_file + '", HTTP_GET, [](){\n  sendProgmem(' + array_name + ', sizeof(' + array_name + '), W_JS);\n});\n'

    return progmem_definitions

    
def compress_json_files(json_files, compressed_json):
    progmem_definitions = ""
    
    if not os.path.exists(str(compressed_json)):
        os.mkdir(str(compressed_json))

    for file in json_files:
        base_file = os.path.basename(str(file))
        original_file = str(file)
        new_file = str(os.path.join(str(compressed_json), str(base_file)))
        print("[+] Compressing " + base_file + "...")
        f_in = open(original_file, encoding='UTF-8')
        content = f_in.read()
        f_in.close()
        with gzip.GzipFile(new_file + ".gz", mode='w') as fo:
            fo.write(content.encode("UTF-8"))
        f_in = open(new_file + ".gz", 'rb')
        content = f_in.read()
        f_in.close()
        array_name = base_file.replace(".", "")
        hex_formatted_content = ""
        hex_content = binascii.hexlify(content)
        hex_content = hex_content.decode("UTF-8")
        hex_content = [hex_content[i:i+2] for i in range(0, len(hex_content), 2)]
        for char in hex_content:
            hex_formatted_content += "0x" + char + ", "
        hex_formatted_content = hex_formatted_content[:-2]
        progmem_definitions += "const char " + array_name + "[] ICACHE_RODATA_ATTR = {" + hex_formatted_content + "};\n"

    return progmem_definitions

def compress_license_file(license_file_path, compressed):
    progmem_definitions = ""
    
    if not os.path.exists(str(compressed)):
        os.mkdir(str(compressed))
    
    base_file = os.path.basename(license_file_path)
    new_file = str(os.path.join(str(compressed), str("LICENSE")))
    print("[+] Compressing " + base_file + "...")
    f_in = open(license_file_path, encoding='UTF-8')
    content = f_in.read()
    f_in.close()
    with gzip.GzipFile(new_file + ".gz", mode='w') as fo:
        fo.write(content.encode("UTF-8"))
    f_in = open(new_file + ".gz", 'rb')
    content = f_in.read()
    f_in.close()
    array_name = base_file.replace(".", "")
    hex_formatted_content = ""
    hex_content = binascii.hexlify(content)
    hex_content = hex_content.decode("UTF-8")
    hex_content = [hex_content[i:i+2] for i in range(0, len(hex_content), 2)]
    for char in hex_content:
        hex_formatted_content += "0x" + char + ", "
    hex_formatted_content = hex_formatted_content[:-2]
    progmem_definitions += "const char " + array_name + "[] ICACHE_RODATA_ATTR = {" + hex_formatted_content + "};\n"
    # copy_files_function += '    if(!LittleFS.exists("/web/' + base_file + '.gz") || force) progmemToSpiffs(' + array_name + ', sizeof(' + array_name + '), "/web/' + base_file + '.gz");\n'

    return progmem_definitions

def _DEF_PAGE_URL(file, _relative_path):
    _base_file = os.path.basename(file)
    _ext_name = os.path.splitext(_base_file)
    _ext_name = _ext_name[1]
    _ext_name = _ext_name[1:]
    _url_name = _base_file.replace(".", "")
    str_url = "http_" + _url_name + "_url"
    str_page_data = "page_data_" + _url_name
    str = "const char " + str_url + "[] ICACHE_RODATA_ATTR = CONFIG_WEBAPP_LOCATION \"" + _relative_path + "\";\n"
    str += "const t_page_data " + str_page_data + "= {.page = (void*) " + _url_name +",.size = sizeof(" + _url_name + ")};\n"
    str += "#define DEFF_PAGE_URL_" + _url_name.upper() + " { .url = " + str_url +", .type= DEFF_HTTP_PAGE_TYPE_GZIP_" + _ext_name.upper() +", .data=(void*) &"+ str_page_data + "}\n"
    return str

#define DEFF_PAGE_URL(_url, _type, _data) {.url=(_url),.type=(_type),.data=(void*)(_data)}

def progmem_file_url(file, root_path):
    progmem_definitions = ""
    relative_path = os.path.relpath(file, root_path)
    relative_path = relative_path.replace("\\", "/")
    progmem_definitions += _DEF_PAGE_URL(file, relative_path) + "\n"
    return progmem_definitions


def progmem_files_url(files_for_url, root_path):
    progmem_definitions = ""
    for file in files_for_url:
        progmem_definitions += progmem_file_url(file, root_path)
    
    return progmem_definitions



def main(project_dir):
    license_file_path = str(os.path.join(str(project_dir), "LICENSE"))
    temp = PurePath('user_components/http_app')
    webfiles_h_file_path = str(os.path.join(str(project_dir / temp), "webfiles.h"))

    dir_web_files = project_dir / PurePath('web_interface')
    datadir = project_dir / temp / PurePath('data')
    compressed = datadir / PurePath('web')

    if not os.path.exists(str(datadir)):
        os.mkdir(str(datadir))

    html_files = []
    css_files = []
    js_files = []
    json_files = []
    lang_files = []
    png_files = []
    ico_files = []
    progmem_definitions = ""

    filelist = Path(dir_web_files).glob('**/*')
    for x in filelist:
        if x.is_file():
            if x.parts[-2] == "compressed" or x.parts[-3] == "compressed":
                continue
            if x.suffix == ".html":
                html_files.append(x)
            elif x.suffix == ".css":
                css_files.append(x)
            elif x.suffix == ".js":
                js_files.append(x)
            elif x.suffix == ".json":
                json_files.append(x)
            elif x.suffix == ".lang":
                lang_files.append(x)
            elif x.suffix == ".png":
                png_files.append(x)
            elif x.suffix == ".ico":
                ico_files.append(x)
    
    progmem_definitions += compress_html_files(html_files, compressed)
    progmem_definitions += compress_css_files(css_files, compressed)
    progmem_definitions += compress_js_files(js_files, compressed)
    progmem_definitions += compress_png_files(png_files, compressed / PurePath('images'))
    progmem_definitions += compress_ico_files(ico_files, compressed / PurePath('images'))
    progmem_definitions += compress_json_files(json_files, compressed / PurePath('json'))
    progmem_definitions += compress_json_files(lang_files, compressed / PurePath('lang'))
    progmem_definitions += compress_license_file(license_file_path, compressed)
    progmem_definitions += "\n"
    progmem_definitions += progmem_files_url(html_files, dir_web_files)
    progmem_definitions += progmem_files_url(js_files, dir_web_files)
    progmem_definitions += progmem_files_url(css_files, dir_web_files)
    progmem_definitions += progmem_files_url(png_files, dir_web_files)
    progmem_definitions += progmem_files_url(ico_files, dir_web_files)
    progmem_definitions += progmem_files_url(json_files, dir_web_files)
    progmem_definitions += progmem_files_url(lang_files, dir_web_files)

    print("[+] Saving everything into webfiles.h...")
    f = open(webfiles_h_file_path, 'w')
    f.write("#ifndef _WEBFILES_H_\n")
    f.write("#define _WEBFILES_H_\n")
    f.write("\n")
    f.write("#ifndef ICACHE_RODATA_ATTR\n")
    f.write("#define ICACHE_RODATA_ATTR \n")
    f.write("#endif\n")
    f.write('\n' + TYPEDEF_PAGE + '\n\n')
    f.write(progmem_definitions)
    f.write("\n")
    f.write("#endif //_WEBFILES_H_")
    f.close()

    print("\n[+] Done, happy uploading :)")



if __name__ == '__main__':
    # execute only if run as the entry point into the program
    try:
        from css_html_js_minify.minify import process_single_html_file, process_single_js_file, process_single_css_file
    except ModuleNotFoundError:
        print("\n[!] Requirements are not satisfied. Please install the 'css-html-js-minify' package by running 'sudo python3 -m pip install css-html-js-minify'.\n")
        exit()
    
    parser = argparse.ArgumentParser(usage="webConverter.py --repopath [path-to-repo]")
    parser.add_argument("--repopath", type=str, help='Path to the repo, if not set make sure to run the script from [repo]/utils/web_converter_python/ directory')

    print("\nwebConverter by @xdavidhu\nModified by Exeland\n")

    args = parser.parse_args()
    if args.repopath != None:
        project_dir = args.repopath
        print("[+] Using manual path '" + args.repopath + "'\n")
    else:
        p = Path.cwd()
        # project_dir = p.parent
        project_dir = p

    main(project_dir)