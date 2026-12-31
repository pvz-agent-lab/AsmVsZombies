"""Negative controls applied to real copies, never the original evidence."""
import json
from pathlib import Path
import sys
import unittest

from verify import equal, validate, Mismatch


class RealTraceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if len(sys.argv) < 2 or not (Path(sys.argv[1]) / 'run.json').is_file():
            raise unittest.SkipTest('supply a real run directory as argument')
        root = Path(sys.argv[1])
        cls.manifest = json.loads((root / 'run.json').read_text())
        cls.rows = [json.loads(line) for line in (root / 'BAB/0-B.jsonl').read_bytes().splitlines()]

    def check_rows(self, rows):
        validate(rows,'B',self.manifest['horizon'],'B',self.manifest['base']['actions'])

    def test_real_trace(self):
        self.check_rows(self.rows)

    def test_missing_intervention(self):
        with self.assertRaisesRegex(Mismatch, 'intervention'):
            self.check_rows([self.rows[0],self.rows[0],*self.rows[2:]])

    def test_missing_boundary(self):
        with self.assertRaisesRegex(Mismatch, 'boundary count'):
            self.check_rows(self.rows[:-1])

    def test_wrong_allocation_key(self):
        row=self.rows[0]
        other=dict(row,poolKeys=[row['poolKeys'][0]+1,*row['poolKeys'][1:]])
        with self.assertRaisesRegex(Mismatch, r'parent.poolKeys\[0\]'):
            equal(row,other,'parent')

    def test_wrong_effect_generation(self):
        row = self.rows[0]
        keys = row['effectKeys']
        with self.assertRaisesRegex(Mismatch, r'parent.effectKeys\[0\]'):
            equal(row, dict(row, effectKeys=[keys[0] ^ 1, *keys[1:]]), 'parent')
        with self.assertRaisesRegex(Mismatch, 'incomplete effect keys'):
            self.check_rows([dict(row, effectKeys=keys[:-1]), *self.rows[1:]])

    def test_corrupt_rng_word(self):
        word=self.rows[-1]['mt']
        other=word[:-8]+f'{int(word[-8:],16)^1:08x}'
        with self.assertRaisesRegex(Mismatch, r'mt\[623\]'):
            equal(word,other,'end.mt')

    def test_order(self):
        with self.assertRaisesRegex(Mismatch, 'order'):
            self.check_rows([*self.rows[:2],self.rows[3],self.rows[2],*self.rows[4:]])

    def test_changed_fp(self):
        changed=dict(self.rows[0],mxcsr=0x1f82)
        with self.assertRaisesRegex(Mismatch, 'FP profile'):
            self.check_rows([changed,*self.rows[1:]])


if __name__=='__main__':
    unittest.main(argv=[sys.argv[0]],verbosity=2)
