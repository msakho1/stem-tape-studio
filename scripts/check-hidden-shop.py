import asyncio
from playwright.async_api import async_playwright, expect

async def main():
    async with async_playwright() as p:
        browser = await p.chromium.launch(headless=True)
        for width, height in [(1280,1800),(420,912)]:
            page = await browser.new_page(viewport={'width':width,'height':height})
            page.on('pageerror',lambda e: print('PAGEERROR:',e))
            try:
                await page.goto('http://localhost:8080/shop',wait_until='domcontentloaded')
                await expect(page).to_have_url('http://localhost:8080/')
                await expect(page.get_by_role('link',name='Stem Tape home',exact=True)).to_be_visible()
                await expect(page.get_by_role('link',name='buy an sp-1',exact=True)).to_have_count(0)
                await page.goto('http://localhost:8080/firmware',wait_until='domcontentloaded')
                await expect(page.get_by_role('link',name='Stem Tape home',exact=True)).to_be_visible()
                await expect(page.get_by_role('link',name='buy an sp-1',exact=True)).to_have_count(0)
                print(f'PASS {width}: /shop redirects home; homepage and firmware navigation omit shop')
            except Exception:
                print(await page.locator('body').aria_snapshot())
                raise
            await page.close()
        await browser.close()

asyncio.run(main())
