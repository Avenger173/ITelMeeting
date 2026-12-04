import re


class AgentError(Exception):
    def __init__(self, code, status=503):
        self.code, self.status = code, status
        super().__init__(code)


class RecordsContext:
    def __init__(self, backend, headers):
        self.backend = backend
        self.headers = headers
        self.snapshots = {}
        self.sources = {}
        self.steps = []
        self.used_characters = {'chat': 0, 'transcript': 0}
        self.skipped = set()

    def coverage(self):
        result = []
        for source, prefix in (('chat', 'C'), ('transcript', 'T')):
            records = [record for identity, record in self.sources.items() if identity.startswith(prefix)]
            high_water = self.snapshots.get(source)
            truncated = sum(bool(record.get('truncated')) for record in records)
            complete = high_water is not None and len(records) == high_water
            result.append(dict(source=source, through_seq=high_water, read_records=len(records),
                               missing_records=None if high_water is None else max(0, high_water-len(records)),
                               complete=complete, text_complete=complete and not truncated,
                               truncated_records=truncated,
                               gap_records=sum(record.get('kind') == 'gap' for record in records)))
        return result

    async def read(self, query):
        source = query['source']
        payload = dict(query)
        if source in self.snapshots:
            payload['through_seq'] = self.snapshots[source]
        reply = await self.backend.post('/agent/records', headers=self.headers, json=payload)
        if reply.status_code == 401:
            raise AgentError('meeting_access_expired', 401)
        if reply.status_code != 200:
            raise AgentError('meeting_records_unavailable')
        try:
            result = reply.json()
        except ValueError:
            raise AgentError('agent_invalid_record_response') from None
        if not isinstance(result, dict) or result.get('source') != source:
            raise AgentError('agent_invalid_record_response')
        for field in ('from_seq', 'through_seq', 'next_seq'):
            if type(result.get(field)) is not int or not 0 <= result[field] <= 9007199254740991:
                raise AgentError('agent_invalid_record_response')
        high_water = result['through_seq']
        if source in self.snapshots and high_water != self.snapshots[source]:
            raise AgentError('agent_record_snapshot_changed')
        if not 0 <= result['from_seq'] <= result['next_seq'] <= high_water:
            raise AgentError('agent_invalid_record_response')
        records = result.get('records')
        if not isinstance(records, list) or len(records) > payload['limit']:
            raise AgentError('agent_invalid_record_response')
        prefix = 'C' if source == 'chat' else 'T'
        previous = result['from_seq']
        accepted = []
        for record in records:
            if not isinstance(record, dict) or not re.fullmatch(prefix+r'[1-9][0-9]*', str(record.get('id', ''))):
                raise AgentError('agent_invalid_record_response')
            sequence = int(record['id'][1:])
            if not previous < sequence <= result['next_seq'] or not isinstance(record.get('text'), str):
                raise AgentError('agent_invalid_record_response')
            previous = sequence
            identity = record['id']
            if identity in self.sources:
                accepted.append(self.sources[identity])
                continue
            remaining = max(0, 12000-self.used_characters[source])
            if remaining == 0:
                self.skipped.add(source)
                continue
            record = dict(record)
            text = record['text'][:min(800, remaining)]
            record['truncated'] = bool(record.get('truncated')) or text != record['text']
            record['text'] = text
            self.used_characters[source] += len(text)
            self.sources[identity] = record
            accepted.append(record)
        self.snapshots[source] = high_water
        self.steps.append(dict(tool='read_meeting_records', source=source, status='succeeded',
                               records=len(accepted), after_seq=result['from_seq'], next_seq=result['next_seq'],
                               through_seq=high_water, has_more=bool(result.get('has_more')),
                               has_earlier=result['from_seq'] > 0))
        return dict(result, records=accepted, coverage=self.coverage(),
                    budget_limited=source in self.skipped)

    async def prepare(self):
        earlier = {}
        for source in ('chat', 'transcript'):
            result = await self.read(dict(source=source, position='recent', after_seq=0, limit=20))
            earlier[source] = [0, result['from_seq']]
        for page_index in range(2):
            for source in ('chat', 'transcript'):
                cursor, stop = earlier[source]
                if cursor >= stop or self.used_characters[source] >= 12000:
                    continue
                result = await self.read(dict(source=source, position='after', after_seq=cursor, limit=min(20, stop-cursor)))
                if result['next_seq'] <= cursor:
                    raise AgentError('agent_invalid_record_response')
                earlier[source][0] = result['next_seq']
        ordered = sorted(self.sources,key=lambda identity:(identity[0],int(identity[1:])))
        return dict(coverage=self.coverage(), records=[self.sources[identity] for identity in ordered],
                    scope='仅当前获准场次的已保存记录快照；不代表转写前或中断期间的全部发言')
