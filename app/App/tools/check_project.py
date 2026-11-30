"""检查 App 工程边界、引用、编码、分层与 QP 移植来源。"""
from pathlib import Path
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from check_readability import main as check_readability
ROOT = Path(__file__).resolve().parents[2]


def without_user(text):
    return re.sub(r'(/\* USER CODE BEGIN ([^*]+)\*/).*?(/\* USER CODE END \2\*/)',
                  lambda m:m[1]+m[3], text, flags=re.S)


def main():
    project=ROOT/'MDK-ARM/app.uvprojx'
    subprocess.run([sys.executable,str(ROOT/'App/tools/apply_qp_to_keil.py')],check=True)
    first=project.read_bytes()
    subprocess.run([sys.executable,str(ROOT/'App/tools/apply_qp_to_keil.py')],check=True)
    assert first==project.read_bytes(), 'Recovery is not idempotent'
    xml=ET.fromstring(first)
    refs=xml.findall('.//FilePath')
    assert len(xml.findall('./Targets/Target'))==1
    assert all((project.parent/p.text).is_file() for p in refs)
    assert len({p.text.lower() for p in refs})==len(refs), 'Duplicate source references'
    includes=xml.findtext('.//Cads/VariousControls/IncludePath').split(';')
    assert all((project.parent/p).is_dir() for p in includes)
    assert all('tools' not in p for p in includes), 'Host fake headers in firmware!'
    assert xml.findtext('.//LDads/umfTarg')=='0'
    assert xml.findtext('.//LDads/ScatterFile')=='../App/bsp/app_standalone_memory.sct'
    assert xml.findtext('.//AfterMake/nStopA1X')=='2'
    checked=0
    for p in (ROOT/'App').rglob('*'):
        if p.suffix in ('.h','.c','.ps1'):
            data=p.read_bytes(); text=data.decode('utf-8-sig')
            if any(ord(c)>127 for c in text): assert data.startswith(b'\xef\xbb\xbf'),str(p)
            checked+=1
    for p in (project, ROOT/'app.ioc'):
        data=p.read_bytes(); assert b'\n' not in data.replace(b'\r\n',b''), f'CRLF: {p}'
    for layer in ('app','service','driver'):
        for p in (ROOT/'App'/layer).glob('*.[ch]'):
            assert not re.search(r'#\s*include.*(?:stm32|cmsis|bsp_internal)',p.read_text(encoding='utf-8-sig')),str(p)
    for p in (ROOT/'App/bsp').glob('*.[ch]'):
        assert not re.search(r'#\s*include\s+"(?:app|actors|app_signals|app_prio)\.h"',p.read_text(encoding='utf-8-sig')),str(p)
    core_irq=(ROOT/'Core/Src/stm32f1xx_it.c').read_text(encoding='utf-8-sig')
    for handler in ('SPI1','DMA1_Channel2','DMA1_Channel3'):
        assert f'void {handler}_IRQHandler(' not in core_irq, f'{handler} handler must only exist in BSP'
    ioc=(ROOT/'app.ioc').read_text(encoding='utf-8-sig')
    baud = re.search(r'^USART2.BaudRate=(\d+)$', ioc, re.M)[1]
    prescaler = re.search(r'^SPI1\.BaudRatePrescaler=(SPI_BAUDRATEPRESCALER_\d+)$', ioc, re.M)[1]
    config = (ROOT/'App/app/app_config.h').read_text(encoding='utf-8-sig')
    core_main = (ROOT/'Core/Src/main.c').read_text(encoding='utf-8-sig')
    assert re.search(r'^#define APP_CFG_RS485_BAUD (\d+)U', config, re.M)[1] == baud
    assert f'huart2.Init.BaudRate = {baud};' in core_main
    assert f'hspi1.Init.BaudRatePrescaler = {prescaler};' in core_main
    bsp=(ROOT/'App/bsp/bsp.c').read_text(encoding='utf-8-sig')
    for irq in ('SPI1','DMA1_Channel2','DMA1_Channel3','EXTI0','EXTI1','EXTI15_10'):
        assert f'NVIC.{irq}_IRQn=true\\:5\\:0' in ioc, f'Unsafe IOC priority: {irq}'
        assert re.search(r'HAL_NVIC_SetPriority\('+irq+r'_IRQn,\s*5,\s*0\)',bsp), f'Priority lost after QF_init: {irq}'
    for irq in ('EXTI0','EXTI1','EXTI15_10'):
        assert f'void {irq}_IRQHandler(' in core_irq
    spi=(ROOT/'App/bsp/bsp_spi.c').read_text(encoding='utf-8-sig')
    assert 'DMA1_Channel2->CMAR' in spi and 'DMA1_Channel3->CMAR' in spi
    assert 'HAL_SPI_TransmitReceive_DMA' not in spi and 'while (' not in spi

    assert 'HAL_NVIC_EnableIRQ(SPI1_IRQn)' in (ROOT/'Core/Src/stm32f1xx_hal_msp.c').read_text(encoding='utf-8-sig')
    source=Path('E:/stm32/sensor-node-fw/sensor-node-fw/Qpc')
    qpc=list((ROOT/'Qpc').rglob('*.[ch]'))
    if source.is_dir():
        for p in qpc: assert p.read_bytes()==(source/p.relative_to(ROOT/'Qpc')).read_bytes(),str(p)
    baseline=ROOT/'build/core_before_regen'
    if baseline.is_dir():
        for p in (ROOT/'Core').rglob('*'):
            if p.is_file() and p.suffix in ('.c','.h'):
                before=(baseline/p.name).read_text(encoding='utf-8-sig')
                if p.name == 'main.c':
                    before = re.sub(r'(huart2.Init.BaudRate = )\d+(;)',
                                    lambda m: m[1] + baud + m[2], before)
                    before = re.sub(r'(hspi1\.Init\.BaudRatePrescaler = )SPI_BAUDRATEPRESCALER_\d+(;)',
                                    lambda m: m[1] + prescaler + m[2], before)
                assert without_user(before)==without_user(p.read_text(encoding='utf-8-sig')), f'Generated region differs: {p}'
    check_readability()
    print(f'PASS: {len(refs)} source references, missing=0; {checked} own source/port files; '
          f'{len(qpc)} QP C/H identical to source; CRLF/BOM/layers/recovery checked')


if __name__=='__main__': main()
