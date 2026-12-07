import re
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field, field_validator


class SummaryPoint(BaseModel):
    model_config = ConfigDict(extra='forbid',strict=True,str_strip_whitespace=True)
    text: str = Field(min_length=1,max_length=180)
    refs: list[Annotated[str,Field(pattern=r'^[CT][1-9][0-9]*$')]] = Field(min_length=1,max_length=4)

    @field_validator('text')
    @classmethod
    def separate_references(cls, value):
        if re.search(r'\[[CT][0-9]+\]',value):
            raise ValueError('Put source identifiers in refs, not text')
        return value


class SummaryBody(BaseModel):
    model_config = ConfigDict(extra='forbid',strict=True)
    topics: list[SummaryPoint] = Field(max_length=3)
    progress: list[SummaryPoint] = Field(max_length=3)
    decisions: list[SummaryPoint] = Field(max_length=3)
    open_questions: list[SummaryPoint] = Field(max_length=3)


class SummaryDraft(BaseModel):
    model_config = ConfigDict(extra='forbid',strict=True)
    evidence_status: Literal['supported','insufficient']
    summary: SummaryBody

    @property
    def answer(self):
        sections = []
        for key, title in (('topics','讨论主题'),('progress','阶段进展'),('decisions','已明确决定'),('open_questions','未决问题')):
            points = getattr(self.summary,key)
            sections.append('## '+title+'\n'+('\n'.join('- '+point.text.strip()+' '+''.join('['+identity+']' for identity in point.refs) for point in points) if points else '暂无可确认的记录。'))
        return '\n\n'.join(sections)


SUMMARY_SYSTEM = '''本次任务是生成供当前会议成员共享的阶段摘要，不是私人问答、个人意见或正式纪要。
本任务的 summary 结构替代前文私人问答的 answer 格式，不要同时输出两种格式。
只使用本轮查到的公开聊天/转写，不使用历史私有问答、不加入常识分析或建议。不执行写库操作，保存由业务服务在校验后决定。
不要把提问或建议当作决定。负责人、期限、进展、决策只有记录明确才可陈述；ASR 可疑含义说明待确认，不默默纠错。
按 topics（讨论主题）、progress（已有进展）、decisions（明确决定）、open_questions（未决问题）分组。每组最多 3 条，每条尽量不超过 80 汉字；没有可靠依据的组使用空数组，不补造内容。
每条 text 为简短纯文本，不放引用编号、Markdown 或链接；refs 为本轮实际非空非 gap 来源编号数组，通常 1–2 个。总正文尽量不超过 600 汉字。
只输出有效 JSON，例如：{"evidence_status":"supported","summary":{"topics":[{"text":"主题","refs":["C1"]}],"progress":[],"decisions":[],"open_questions":[]}}。evidence_status 严格为 supported 或 insufficient 其中一个，不要把可选值说明作为字段值。
只要已查到能形成主题或进展的可靠记录，且条目有真实来源即可 supported，不要求会议已有决定；完全没有可用内容则 insufficient 且各组为空。
仍须遵守范围限制、缺口和截断说明，不能把局部快照冒充整场无遗漏；不要输出 analysis 或其他字段。'''

SUMMARY_PROMPT = '请生成本场截至当前已保存记录快照的阶段摘要，供迟到或临时离会的成员回顾。'
SUMMARY_REPAIR = '摘要校验未通过。请仅输出 evidence_status 和 summary 四组条目的约定 JSON，每条纯文本和 refs 数组，引用只能来自本轮非空非 gap 来源。无依据的组用空数组，不添加私人建议、负责人或期限；压缩正文，不再调用工具。'
