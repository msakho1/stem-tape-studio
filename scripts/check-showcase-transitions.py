import asyncio, io, json
from pathlib import Path
from PIL import Image
import numpy as np
from playwright.async_api import async_playwright, expect
OUT=Path('/tmp/browser/chapter-five-routing')
CANVAS="document.querySelector('[data-testid=showcase-model] canvas')"
SCROLL="""p => {const st=document.querySelector('[data-testid=product-story]'),cs=st.querySelectorAll('.st-story__chapter'),stage=st.querySelector('.st-story__stage');const extra=cs[0].offsetHeight-cs[1].offsetHeight,span=st.offsetHeight-stage.offsetHeight;window.scrollTo(0,st.getBoundingClientRect().top+scrollY+extra+(span-extra)*p/4.4)}"""
async def at(page,p):
    await page.evaluate(SCROLL,p)
    await page.wait_for_function(f"p => Math.abs(Number({CANVAS}?.dataset.waveProgress)-p)<0.01",arg=p)
async def shot(page,name):
    data=await page.screenshot(path=str(OUT/(name+'.png')))
    return np.asarray(Image.open(io.BytesIO(data)).convert('RGB'),dtype=float)
async def main():
    async with async_playwright() as pw:
        browser=await pw.chromium.launch(headless=True,args=['--use-gl=angle','--use-angle=swiftshader','--enable-unsafe-swiftshader'])
        for name,w,h in [('desktop',1280,1800),('mobile',420,757)]:
            ctx=await browser.new_context(viewport={'width':w,'height':h},reduced_motion='reduce')
            page=await ctx.new_page();errors=[]
            page.on('pageerror',lambda e:errors.append(str(e)))
            try:
                await page.goto('http://localhost:8080/',wait_until='domcontentloaded')
                await expect(page.get_by_test_id('showcase-model')).to_have_attribute('data-live','true')
                for p,label,mixes in [(3.60,'song-a',[0,0,0,0]),(3.80,'first-swaps',None),(4,'held-mashup',[0,1,1,0]),(4.25,'last-swaps',None),(4.4,'song-b',[1,1,1,1])]:
                    await at(page,p)
                    state=json.loads(await page.evaluate(f'{CANVAS}.dataset.waveSequence'))
                    assert state['routing']=='two-sources-four-outputs',state
                    if mixes is not None: assert state['mixes']==mixes,state
                    if p==4: assert state['held'] and not state['complete'];middle=await shot(page,name+'-'+label)
                    else: await shot(page,name+'-'+label)
                    if p==4.4: assert state['complete'] and not state['held']
                await at(page,4);back=await shot(page,name+'-reverse')
                diff=float(np.abs(middle-back).mean());assert diff<0.5,diff
                for p in [0,1,2,3]:
                    await at(page,p)
                    assert await page.evaluate(f'{CANVAS}.dataset.waveChapter')==str(p)
                assert not errors,errors
                print(f'PASS {name}: two sources, four outputs, A → held mashup → B, reverse pixel diff {diff:.3f}, other chapters reached')
            except Exception:
                print(await page.locator('body').aria_snapshot());await page.screenshot(path=str(OUT/'failure.png'));raise
            await ctx.close()
        await browser.close()
asyncio.run(main())
