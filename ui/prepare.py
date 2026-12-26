from pathlib import Path
import re
root=Path(__file__).parent
for role in ('host','viewer'):
    html=(root/'design'/f'{role}-original.html').read_text()
    html=re.sub(r'<script\b[^>]*>.*?</script>', '',html,flags=re.S|re.I)
    html=re.sub(r'<link\b[^>]*>', '',html,flags=re.I)
    html=re.sub(r'<style\b[^>]*>.*?</style>', '',html,flags=re.S|re.I)
    # The real Windows caption replaces the static mock window chrome.
    html=re.sub(r'<!-- Desktop Window Title Bar -->\s*<header\b.*?</header>', '',html,flags=re.S)
    html=html.replace('min-h-[1024px] flex items-center justify-center p-page-margin','min-h-screen flex items-center justify-center p-gutter-md')
    html=html.replace('data-stitch-vh="min-h-[1024px]===min-h-screen"','')
    if role=='host':
        html=html.replace('<input type="text" inputmode="numeric"','<input id="host-port" maxlength="5" type="text" inputmode="numeric"',1)
        html=html.replace('<select class=', '<select id="quality-select" class=',1)
        html=html.replace('<option value="50" selected', '<option value="25">Low (25%)</option><option value="50" selected',1)
        html=html.replace('<input type="password" autocomplete="new-password" placeholder="Leave blank to approve each connection manually"','<input id="host-password" maxlength="63" type="password" autocomplete="off" placeholder="Optional session password"',1)
        html=html.replace('>Ready</span>',' id="host-badge-text">Ready</span>',1)
        html=html.replace('<button data-component-id="button-secondary"', '<button id="agent-chat" data-component-id="button-secondary"',1)
        html=re.sub(r'(<ul id="address-list"[^>]*>).*?(</ul>)',r'\1<li class="p-gutter-md font-body text-body-sm">Loading local addresses…</li>\2',html,flags=re.S)
        html=html.replace('<button data-component-id="button-with-icon"', '<button id="refresh-ip-btn" data-component-id="button-with-icon"',1)
        html=html.replace('<button data-component-id="button-with-icon"', '<button id="received-files-btn" data-component-id="button-with-icon"',1)
        html=html.replace('<select class=', '<select id="monitor-select" class=',1)
        html=re.sub(r'(<select id="monitor-select"[^>]*>).*?(</select>)',r'\1\2',html,flags=re.S)
    else:
        html=html.replace('id="computer-address-input" type="text"','id="computer-address-input" maxlength="253" type="text"')
        html=html.replace('<input type="text" inputmode="numeric"', '<input id="viewer-port" maxlength="5" type="text" inputmode="numeric"',1)
        html=html.replace('<input type="password" autocomplete="current-password"', '<input id="viewer-password" maxlength="63" type="password" autocomplete="off"',1)
        html=html.replace('<select class=', '<select id="viewer-video" class=',1)
        html=re.sub(r'<option value="h264"[^>]*>.*?</option>','',html,flags=re.S)
        html=html.replace('Lossless / JPEG frames','JPEG compatibility')
        html=html.replace('<p class="font-body text-body-sm text-light-on-surface-variant text-pretty"','<p id="viewer-status" class="font-body text-body-sm text-light-on-surface-variant text-pretty"',1)
        html=html.replace('<div class="w-full min-h-24 rounded','<div id="saved-computers" class="w-full min-h-24 rounded',1)
    html=html.replace('</head>','<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; script-src \'unsafe-inline\'; style-src \'unsafe-inline\'; font-src data:; img-src data:; connect-src \'none\'; frame-src \'none\'; base-uri \'none\'; form-action \'none\'"><!--CSS--></head>')
    html=html.replace('</body>','<!--BRIDGE--></body>')
    (root/'generated'/f'{role}.html').write_text(html)
