import asyncio
from pathlib import Path
from playwright.async_api import async_playwright, expect
OUT=Path('/tmp/browser/no-flat-model')
OUT.mkdir(parents=True, exist_ok=True)
BAD="img[src*='stem-tape-sp1-outline'], .st-tutorial__flat, .st-story__fallback, .st-stage .st-surface"
CASES=[('/', 'product-story', 'showcase-model'),('/instrument','instrument-stage','instrument-stage'),('/device','sp1-uploader-model','sp1-uploader-model'),('/firmware#hw-power-on','hw-lesson-power-on','sp1-tutorial')]
async def run(browser,path,parent,model,mode,width,height):
    ctx=await browser.new_context(viewport={'width':width,'height':height})
    page=await ctx.new_page(); errors=[];page.on('pageerror',lambda e:errors.append(str(e)))
    gate=asyncio.Event();requested=asyncio.Event()
    async def asset(route):
        requested.set()
        if mode=='failure': await route.abort()
        else: await gate.wait(); await route.continue_()
    await page.route('**/sp1-stemtape-v1.glb',asset)
    # Record even a one-frame insertion of the retired loading visuals.
    await page.add_init_script("""window.__flatSeen=false;new MutationObserver(()=>{if(document.querySelector(\"img[src*='stem-tape-sp1-outline'],.st-tutorial__flat,.st-story__fallback,.st-stage .st-surface\"))window.__flatSeen=true;}).observe(document,{subtree:true,childList:true});""")
    try:
        await page.goto('http://localhost:8080'+path,wait_until='domcontentloaded')
        host=page.get_by_test_id(parent)
        await expect(host).to_be_attached()
        if path == '/device' and width < 640:
            await expect(host).to_be_hidden()
            await expect(page.locator(BAD)).to_have_count(0)
            assert not await page.evaluate('window.__flatSeen')
            print(f'PASS {path} {width}px {mode}: uploader illustration intentionally hidden, no flat flash')
            return
        await host.scroll_into_view_if_needed()
        if parent=='hw-lesson-power-on':
            await expect(host).to_have_attribute('data-open','true')
        await requested.wait()
        await expect(page.locator(BAD)).to_have_count(0)
        if mode=='failure':
            await expect(host.get_by_role('status')).to_be_visible()
        else:
            await page.screenshot(path=str(OUT/(parent+f'-{width}-loading.png')))
            if path=='/':await expect(page.get_by_test_id(model)).to_have_attribute('data-live','false')
            if path in ['/instrument','/device']:await expect(page.get_by_test_id(model)).to_have_attribute('data-surface','loading')
            gate.set()
            live=page.get_by_test_id(model)
            await expect(live).to_have_attribute('data-live' if path=='/' or path.startswith('/firmware') else 'data-surface','true' if path=='/' or path.startswith('/firmware') else '3d')
        await expect(page.locator(BAD)).to_have_count(0)
        assert not await page.evaluate('window.__flatSeen'),'Flat model flashed'
        assert not errors,errors
        print(f'PASS {path} {width}px {mode}: no flat rendering or transient flash')
    except Exception:
        print(await page.locator('body').aria_snapshot());await page.screenshot(path=str(OUT/'failure.png'));raise
    finally:
        gate.set();await ctx.close()
async def main():
    async with async_playwright() as p:
        browser=await p.chromium.launch(headless=True,args=['--use-gl=angle','--use-angle=swiftshader','--enable-unsafe-swiftshader'])
        for width,height in [(1280,1800),(420,757)]:
            for path,parent,model in CASES:
                for mode in ['loading','failure']:await run(browser,path,parent,model,mode,width,height)
        await browser.close()
asyncio.run(main())
