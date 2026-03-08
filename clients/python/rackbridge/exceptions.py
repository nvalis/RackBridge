"""Typed exceptions for RackBridge RPC errors."""


class RackBridgeError(Exception):
    """Base exception for all RackBridge errors."""

    def __init__(self, message: str, code: int):
        super().__init__(message)
        self.code = code


# Application-level errors

class ModuleNotFoundError(RackBridgeError):
    """Module ID does not exist in the patch."""
    pass


class ModelNotFoundError(RackBridgeError):
    """Plugin/model slug not found among installed plugins."""
    pass


class PortOccupiedError(RackBridgeError):
    """Input port already has a cable connected."""
    pass


class InvalidPortError(RackBridgeError):
    """Parameter or port ID is out of range."""
    pass


class CableNotFoundError(RackBridgeError):
    """Cable ID does not exist."""
    pass


class AuthError(RackBridgeError):
    """Authentication required or token rejected."""
    pass


# JSON-RPC protocol errors

class ParseError(RackBridgeError):
    """Server received invalid JSON."""
    pass


class InvalidRequestError(RackBridgeError):
    """Request object is not a valid JSON-RPC 2.0 request."""
    pass


class MethodNotFoundError(RackBridgeError):
    """RPC method does not exist."""
    pass


class InvalidParamsError(RackBridgeError):
    """Invalid method parameters."""
    pass


class InternalError(RackBridgeError):
    """Internal server error."""
    pass


class TimeoutError(RackBridgeError):
    """Response was not received within the timeout."""

    def __init__(self, message: str = "Request timed out"):
        super().__init__(message, code=0)


_CODE_MAP: dict[int, type[RackBridgeError]] = {
    -1: ModuleNotFoundError,
    -3: ModelNotFoundError,
    -4: PortOccupiedError,
    -5: InvalidPortError,
    -6: CableNotFoundError,
    -7: AuthError,
    -32700: ParseError,
    -32600: InvalidRequestError,
    -32601: MethodNotFoundError,
    -32602: InvalidParamsError,
    -32603: InternalError,
}


def raise_for_error(code: int, message: str) -> None:
    """Raise the appropriate typed exception for an RPC error code."""
    exc_class = _CODE_MAP.get(code, RackBridgeError)
    raise exc_class(message, code=code)
