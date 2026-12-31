# SPDX-License-Identifier: GPL-2.0-only
"""Preserve the existing PulseAudio name used by the r8 camera."""
import hashlib

BASE_UCM = '59510ded490dd78860761216a6db6a7f0d225af042c6d10132bdcb156eb1bcf8'
PRIMARY = '''	Include.pmes.File "/codecs/msm8953-wcd/PrimaryMicEnableSeq.conf"
	Include.pmds.File "/codecs/msm8953-wcd/PrimaryMicDisableSeq.conf"'''
SECONDARY = '''	Include.smes.File "/codecs/msm8953-wcd/SecondaryMicEnableSeq.conf"
	Include.smds.File "/codecs/msm8953-wcd/SecondaryMicDisableSeq.conf"'''
TOP_SEQ = '''	EnableSequence [
		cset "name='ADC3 Volume' 6"
		cset "name='ADC2 MUX' INP3"
		cset "name='CIC1 MUX' AMIC"
		cset "name='DEC1 MUX' ADC2"
		cset "name='TX1 Digital Volume' 96"
	]
	DisableSequence [
		cset "name='TX1 Digital Volume' 84"
		cset "name='DEC1 MUX' ZERO"
		cset "name='ADC2 MUX' ZERO"
	]'''


def ucm(data, profile):
    if hashlib.sha256(data).hexdigest() != BASE_UCM:
        raise ValueError('Unsupported or customized HiFi.conf')
    if profile == 'stock':
        return data
    if profile not in ('top', 'eans'):
        raise ValueError('Unknown configuration')
    s = data.decode('utf-8')
    for old, new in [
        ('Comment "Primary Microphone"', 'Comment "Built-in microphone (top)"'),
        ('Comment "Secondary Microphone"', 'Comment "Built-in microphone (bottom)"'),
        (PRIMARY, TOP_SEQ),
        (SECONDARY, PRIMARY)
    ]:
        if s.count(old) != 1:
            raise ValueError('Unexpected UCM section')
        s = s.replace(old, new)
    return s.encode('utf-8')
