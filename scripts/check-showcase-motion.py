"""Homepage regression: Reduce motion never suppresses native-scroll animation."""
import asyncio, io, json
from pathlib import Path
import numpy as np
from PIL import Image
from playwright.async_api import async_playwright, expect

CANVAS = "document.querySelector('[data-testid=showcase-model] canvas')"
SCROLL = """([intro, chapter]) => { const st = document.querySelector('[data-testid=product-story]'); const c = st.querySelectorAll('.st-story__chapter'); const stage = st.querySelector('.st-story__stage'); const extra = c[0].offsetHeight - c[1].offsetHeight; const span = st.offsetHeight - stage.offsetHeight; const top = st.getBoundingClientRect().top + window.scrollY; window.scrollTo(0, top + extra * intro + (span - extra) * chapter / 4.4); return extra; }"""
async def at(page, intro, chapter):
    extra = await page.evaluate(SCROLL, [intro, chapter])
    await page.wait_for_function(f"([i, p]) => {{const d = {CANVAS}?.dataset; return d?.intro && Math.abs(JSON.parse(d.intro).intro-i)<0.01 && Math.abs(Number(d.waveProgress)-p)<0.02}}", arg=[intro, chapter])
    return extra
async def picture(page, name):
    data = await page.screenshot(path=str(Path('/tmp/browser/showcase-always-animate') / (name+'.png')))
    return np.asarray(Image.open(io.BytesIO(data)).convert('RGB'), dtype=float)
async def run(browser, label, width, height, motion):
    ctx = await browser.new_context(viewport={'width':width,'height':height}, reduced_motion=motion)
    page = await ctx.new_page(); errors=[]
    page.on('pageerror', lambda e: errors.append(str(e)))
    page.on('console', lambda m: m.type == 'error' and print('CONSOLE ERROR:', m.text))
    try:
        await page.goto('http://localhost:8080/', wait_until='domcontentloaded')
        await expect(page.get_by_test_id('showcase-model')).to_have_attribute('data-live','true')
        await expect(page.get_by_test_id('showcase-chapter-0')).to_be_visible()
        assert await page.evaluate("matchMedia('(prefers-reduced-motion: reduce)').matches") == (motion=='reduce')
        extra=await at(page,0,0); assert extra>height, extra
        state=json.loads(await page.evaluate(f'{CANVAS}.dataset.intro'))
        assert state['setup'] and not state['product'],state
        start=await picture(page,label+'-start')
        await at(page,0.46,0); middle=await picture(page,label+'-middle')
        assert np.abs(start-middle).mean()>1, 'Scene did not visibly change'
        for chapter in [1,2,3,4]:
            await at(page,1,chapter)
            assert await page.evaluate(f'{CANVAS}.dataset.waveChapter') == str(chapter)
        await at(page,0.46,0); reverse=await picture(page,label+'-reverse')
        diff=float(np.abs(middle-reverse).mean()); assert diff<0.5,diff
        await at(page,0,0)
        state=json.loads(await page.evaluate(f'{CANVAS}.dataset.intro')); assert state['setup'] and not state['product']
        assert not errors,errors
        print(f'PASS {label}: motion={motion}, intro scroll={extra}px, visible transformation, all 5 chapters, reverse diff={diff:.3f}')
    except Exception:
        print('FAILED at',page.url); print(await page.locator('body').aria_snapshot())
        await page.screenshot(path='/tmp/browser/showcase-always-animate/failure.png'); raise
    finally:
        await ctx.close()
async def main():
    async with async_playwright() as p:
        browser=await p.chromium.launch(headless=True,args=['--use-gl=angle','--use-angle=swiftshader','--enable-unsafe-swiftshader'])
        for label,w,h,m in [('desktop-reduce',1280,1800,'reduce'),('desktop-normal',1280,1800,'no-preference'),('mobile-reduce',420,757,'reduce'),('mobile-normal',420,757,'no-preference')]:
            await run(browser,label,w,h,m)
        await browser.close()
asyncio.run(main())
