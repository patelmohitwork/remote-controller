from pathlib import Path
from base64 import b64encode
root=Path(__file__).parent
css=(root/'generated/app.css').read_text()
fonts=''
families={'red-hat-display':('Red Hat Display',[600,700]),'instrument-sans':('Instrument Sans',[400,500,600]),'source-code-pro':('Source Code Pro',[500])}
for basename,(name,weights) in families.items():
    for weight in weights:
        data=b64encode((root/'fonts'/f'{basename}-latin-{weight}-normal.woff2').read_bytes()).decode()
        fonts+=f"@font-face{{font-family:'{name}';font-weight:{weight};font-style:normal;src:url(data:font/woff2;base64,{data}) format('woff2');font-display:swap}}\n"
data=b64encode((root/'fonts/material.woff2').read_bytes()).decode()
fonts+=f"@font-face{{font-family:'Material Symbols Outlined';font-weight:400;font-style:normal;src:url(data:font/woff2;base64,{data}) format('woff2');font-display:block}}"
header='#pragma once\n#include <string>\nnamespace rcweb {\n'
for role in ('host','viewer'):
    html=(root/'generated'/f'{role}.html').read_text()
    html=html.replace('<!--CSS-->','<style>'+fonts+css+'</style>').replace('<!--BRIDGE-->','<script>'+(root/f'{role}.js').read_text()+'</script>')
    # Prevent the HTML input from injecting active external content.
    assert '<script src=' not in html and '<link ' not in html and 'url(https://' not in html
    assert len(html.encode('utf-16-le'))<2*1024*1024 and ')RCWEB"' not in html
    (root/'generated'/f'{role}-embedded.html').write_text(html)
    header+=f'inline const wchar_t* {role}Html() {{static const std::wstring page=[](){{std::wstring out; out.reserve({len(html)});\n'+''.join('out+=LR"RCWEB('+html[i:i+7000]+')RCWEB";\n' for i in range(0,len(html),7000))+'return out;}();return page.c_str();}\n'
header+='}\n'
(root.parent/'common/viewer/WebUiHtml.h').write_text(header)
