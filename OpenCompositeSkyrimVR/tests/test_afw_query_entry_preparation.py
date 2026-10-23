import copy
import unittest
from afw_query_entry_preparation import query_coverage


def covered():
    rows=[]
    for frame in range(4):
        state=dict(tracked=True,entriesKnown=True,uncertain=False,failed=False,commandLists=3,stateSwaps=4,protectionChanges=2,entryPreparations=7)
        rows += [('run',dict(event='query_checkpoint',boundary='frame_begin',phase=3,frame=frame,state=copy.deepcopy(state))),
                 ('run',dict(event='frame_end',phase=3,frame=frame,colorFrame=True,queryState=copy.deepcopy(state)))]
    return rows


class CommandListCoverageTests(unittest.TestCase):
    def test_complete_intervals(self):
        result=query_coverage(covered())
        self.assertTrue(result['queryCoverage'])
        self.assertEqual((result['commandLists'],result['contextStateSwaps']),(3,4))

    def test_late_loss_rejected(self):
        for key,value in [('tracked',False),('entriesKnown',False),('uncertain',True),('failed',True)]:
            with self.subTest(key=key):
                rows=covered();rows[-1][1]['queryState'][key]=value
                self.assertFalse(query_coverage(rows)['queryCoverage'])

    def test_missing_preparation_rejected(self):
        rows=covered();rows[-1][1]['queryState']['entryPreparations']-=1
        self.assertFalse(query_coverage(rows)['queryCoverage'])

    def test_missing_interval_end_rejected(self):
        self.assertFalse(query_coverage(covered()[:-1])['queryCoverage'])

    def test_unobserved_command_list_rejected(self):
        rows=covered()
        for _,row in rows:row.get('state',row.get('queryState'))['commandLists']=0
        self.assertFalse(query_coverage(rows)['queryCoverage'])

    def test_run_identity_required(self):
        rows=covered();rows[-1]=('other-run',rows[-1][1])
        self.assertFalse(query_coverage(rows)['queryCoverage'])


if __name__=='__main__':unittest.main()
