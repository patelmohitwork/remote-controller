from pathlib import Path
import os
from playwright.sync_api import sync_playwright
ROOT=Path(__file__).parent
with sync_playwright() as p:
    browser=p.chromium.launch(executable_path=os.environ.get('CHROMIUM_EXECUTABLE'),args=['--no-sandbox'])
    for role,viewport in [('host',{'width':610,'height':800}),('viewer',{'width':610,'height':540})]:
        page=browser.new_page(viewport=viewport)
        errors=[];outside=[]
        page.on('pageerror',lambda e:errors.append(str(e)))
        page.on('request',lambda r: outside.append(r.url) if r.url.startswith(('http:','https:')) else None)
        page.goto('about:blank')
        page.evaluate("""() => {window.__posted=[];window.__receive=null;window.chrome=window.chrome||{};window.chrome.webview={postMessage:s=>__posted.push(s),addEventListener:(name,fn)=>{if(name==='message')window.__receive=fn}};}""")
        page.set_content((ROOT/'generated'/f'{role}-embedded.html').read_text())
        assert page.evaluate('__posted')==['ready'],(role,page.evaluate('__posted'))
        if role=='host':
            state=dict(type='host',initialize=True,status='Ready to share. Choose a display and start.',running=False,stopping=False,connected=False,disconnect=False,copyText='Copy IP',port='5000',quality=50,selectedAddress=0,addresses=[dict(name='Ethernet (vEthernet (Default Switch))',ip='192.168.50.1'),dict(name='Wi-Fi',ip='192.168.50.20'),dict(name='Tailscale',ip='100.100.50.3')],monitors=['Primary - DISPLAY1 (2560 x 1440)','Secondary - DISPLAY2 (1920 x 1080)'],selectedMonitor=0)
            page.evaluate('(data)=>window.__receive({data})',state)
            assert page.get_by_text('192.168.50.20').count()==1
            assert page.locator('#disconnect-viewer-btn').is_disabled()
            page.locator('#host-password').fill('demo|pass')
            page.locator('#monitor-select').select_option('1')
            page.locator('#start-sharing-btn').click()
            assert page.evaluate('__posted.at(-1)')=='start|5000|50|demo%7Cpass|1'
            assert page.locator('#host-password').input_value()==''
            state.update(initialize=False,running=True,connected=True,disconnect=True,status='Connected: fictional test')
            page.evaluate('(data)=>window.__receive({data})',state)
            assert page.locator('#monitor-select').is_disabled()
            page.locator('#disconnect-viewer-btn').click();assert page.evaluate('__posted.at(-1)')=='disconnect'
            page.locator('#start-sharing-btn').click();assert page.evaluate('__posted.at(-1)')=='stop'
            state.update(running=False,connected=False,disconnect=False,status='Ready to share. Choose a display and start.')
            page.evaluate('(data)=>window.__receive({data})',state)
            page.locator('#copy-ip-btn').click();assert page.evaluate('__posted.at(-1)')=='copy|0'
        else:
            state=dict(type='viewer',initialize=True,status='Connect only to a computer you own or have permission to use.',address='',port='5000',h264=True,video='auto',contacts=[])
            page.evaluate('(data)=>window.__receive({data})',state)
            assert page.get_by_text('No saved computers yet.').count()==1
            page.locator('#paste-address-btn').click();assert page.evaluate('__posted.at(-1)')=='paste'
            page.evaluate("(data)=>window.__receive({data})",dict(type='paste',address='192.168.50.20',status=''))
            page.locator('#viewer-password').fill('demo|pass')
            page.locator('#connect-btn').click()
            assert page.evaluate('__posted.at(-1)')=='connect|192.168.50.20|5000|demo%7Cpass|auto'
            assert page.locator('#viewer-password').input_value()==''
            state.update(initialize=False,status='Pairing rejected')
            page.evaluate('(data)=>window.__receive({data})',state)
            assert not page.locator('#connect-btn').is_disabled()
        page.evaluate('document.fonts.ready')
        assert not errors,errors
        assert not outside,outside
        page.screenshot(path=str(ROOT/'generated'/f'{role}-preview.png'),full_page=True)
        print(role,'HTML event, state, disabled controls, and no external request checks passed')
        page.close()
    browser.close()
