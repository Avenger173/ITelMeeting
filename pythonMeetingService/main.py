import asyncio
import hmac
import os
from contextlib import asynccontextmanager

from fastapi import FastAPI, HTTPException, Request
from fastapi.exceptions import RequestValidationError
from fastapi.exception_handlers import request_validation_exception_handler
from fastapi.responses import JSONResponse
from pydantic import BaseModel, ConfigDict, Field

from settings import load_settings
from speech import SpeechEngine, SpeechError
from recorder_manager import RecorderManager


class TranscriptionRequest(BaseModel):
    model_config = ConfigDict(extra='forbid', strict=True)
    audio_base64: str = Field(min_length=4, max_length=15360000)
    sample_rate: int = 16000
    channels: int = 1
    request_id: str = Field(default='', max_length=128)


class TranscriptionResponse(BaseModel):
    ok: bool
    request_id: str
    text: str
    language: str
    backend: str
    model: str
    audio_ms: int
    latency_ms: int
    rtf: float
    note: str


class RecorderRequest(BaseModel):
    model_config = ConfigDict(extra='forbid', strict=True)
    run_id: str = Field(min_length=26,max_length=26)
    session_id: str = Field(min_length=26,max_length=26)
    room: str = Field(min_length=1,max_length=128)
    token: str = Field(min_length=1,max_length=16384,repr=False)
    url: str = Field(min_length=1,max_length=512)
    signal_url: str = Field(min_length=1,max_length=512)


class RequestSizeLimit:
    def __init__(self, app, max_bytes):
        self.app, self.max_bytes = app, max_bytes

    async def __call__(self, scope, receive, send):
        if scope['type'] != 'http':
            await self.app(scope, receive, send)
            return
        consumed = 0
        exceeded = False

        async def bounded_receive():
            nonlocal consumed, exceeded
            message = await receive()
            consumed += len(message.get('body', b''))
            if consumed > self.max_bytes:
                exceeded = True
                raise HTTPException(status_code=413, detail='request_too_large')
            return message

        async def bounded_send(message):
            if exceeded and message['type'] == 'http.response.start':
                message = dict(message, status=413)
            await send(message)

        await self.app(scope, bounded_receive, bounded_send)


def create_app(settings=None, engine=None):
    settings = settings or load_settings()
    internal_key = os.getenv('SMARTMEET_INTERNAL_KEY', '').strip()
    if os.getenv('SMARTMEET_SERVICE_ROLE') == 'server' and len(internal_key) < 32:
        raise RuntimeError('Server profile requires internal service authentication')

    @asynccontextmanager
    async def lifespan(application):
        application.state.speech = engine or SpeechEngine(settings)
        application.state.recorders = RecorderManager(settings)
        try:
            yield
        finally:
            await application.state.recorders.close()
            await asyncio.to_thread(application.state.speech.close)

    application = FastAPI(title='SmartMeet Meeting Service', version='0.1.0', lifespan=lifespan)
    @application.middleware('http')
    async def internal_auth(request, call_next):
        supplied = request.headers.get('X-SmartMeet-Internal-Key', '')
        if internal_key and request.url.path != '/healthz' and not hmac.compare_digest(supplied.encode(), internal_key.encode()):
            return JSONResponse(status_code=403, content={'detail': 'internal_access_denied'})
        return await call_next(request)
    @application.exception_handler(RequestValidationError)
    async def validation_error(request, error):
        if request.url.path == '/recorders':
            return JSONResponse(status_code=422,content={'detail':'invalid_recorder_request'})
        return await request_validation_exception_handler(request,error)
    application.add_middleware(RequestSizeLimit, max_bytes=settings.max_audio_seconds * 48000 * 2 * 2 * 4 // 3 + 4096)

    @application.get('/healthz')
    async def healthz(request: Request):
        return dict(ok=True, service='smartmeet-meeting', asr=request.app.state.speech.health(),recorders=request.app.state.recorders.health())

    @application.post('/recorders',status_code=202)
    async def start_recorder(payload: RecorderRequest, request: Request):
        try:
            return await request.app.state.recorders.start(payload.model_dump())
        except SpeechError as error:
            raise HTTPException(status_code=error.status,detail=error.code) from None

    @application.get('/recorders/{run_id}')
    async def recorder_status(run_id: str, request: Request):
        manager = request.app.state.recorders
        job = manager.jobs.get(run_id)
        if job is None:
            raise HTTPException(status_code=404,detail='recorder_not_found')
        return manager.view(job)

    @application.post('/transcribe', response_model=TranscriptionResponse)
    async def transcribe(payload: TranscriptionRequest, request: Request):
        try:
            return await request.app.state.speech.transcribe(payload.audio_base64, payload.sample_rate,
                                                             payload.channels, payload.request_id)
        except SpeechError as error:
            raise HTTPException(status_code=error.status, detail=error.code) from None

    return application


app = create_app()
