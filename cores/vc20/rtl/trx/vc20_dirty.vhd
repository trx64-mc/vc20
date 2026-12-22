-- TRX VC-20 core (T350 S12): which 4 KB pieces of the flash image the machine has changed (a program, an erase), for the app's write-back. 2048 pieces cover 8 MB.
-- The flash chip marks (mk_*), the app asks per piece: a write of CART_DIRTY_CMD b0 with the piece in CART_DIRTY_IDX tests the piece and clears it (the app clears
-- first and copies after, so a change that comes in between is marked again and taken the next time); b1 clears the "any" flag, which is set with every mark. Both are
-- toggles of the register block (cpu_clk), taken here on sys_clk with a double synchroniser; the answers go back the same way. A power cycle of the cartridge clears the map.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_dirty is
  port (
    clk      : in  std_logic;
    clr      : in  std_logic;                         -- one clock: a new image
    mk_go    : in  std_logic;
    mk_piece : in  unsigned(10 downto 0);
    mk_cnt   : in  unsigned(11 downto 0);
    idx      : in  std_logic_vector(10 downto 0);     -- from the register block, stable while a command is open
    cmd_tgl  : in  std_logic;
    any_tgl  : in  std_logic;
    res      : out std_logic;
    ack_tgl  : out std_logic;
    any_q    : out std_logic
  );
end entity;

architecture rtl of vc20_dirty is
  type ram_t is array (0 to 2047) of std_logic;
  signal m : ram_t := (others => '0');
  attribute ram_style : string;
  attribute ram_style of m : signal is "block";
  signal we, din, dq : std_logic := '0';
  signal ad : unsigned(10 downto 0) := (others => '0');
  signal mp, pp : unsigned(10 downto 0) := (others => '0');   -- the marks in hand (mp, mc) and the one that came while they were
  signal mc, pc : unsigned(11 downto 0) := (others => '0');
  signal cs, as : std_logic_vector(2 downto 0) := "000";
  signal cd : std_logic := '0';                                -- the last command toggle taken
  signal sw : unsigned(11 downto 0) := x"800";
  signal ack_i, any_i : std_logic := '0';
  type s_t is (S_IDLE, S_RD, S_CAP);
  signal st : s_t := S_IDLE;
  signal res_i : std_logic := '0';
  attribute ASYNC_REG : string;
  attribute ASYNC_REG of cs, as : signal is "TRUE";
begin
  res <= res_i; ack_tgl <= ack_i; any_q <= any_i;
  process (clk)
  begin
    if rising_edge(clk) then
      if we = '1' then m(to_integer(ad)) <= din; end if;
      dq <= m(to_integer(ad));
    end if;
  end process;

  -- One port, one thing at a time: the clearing after a power cycle, then a test (three clocks: the address stays put until the piece has been read and cleared),
  -- else the marks. A mark that is asked for while a test runs waits for it, so a test never clears a mark that came after its read, and never reads a piece
  -- other than the one it was asked for. The marks never come closer than a few clocks (a program takes four bus cycles, an erase waits for its time), and one
  -- more may wait (pp, pc) in case they do.
  process (clk)
  begin
    if rising_edge(clk) then
      cs <= cs(1 downto 0) & cmd_tgl;
      as <= as(1 downto 0) & any_tgl;
      we <= '0';
      if as(2) /= as(1) then any_i <= '0'; end if;
      if clr = '1' then
        sw <= (others => '0'); any_i <= '0'; mc <= (others => '0'); pc <= (others => '0'); st <= S_IDLE;
      else
        if mk_go = '1' then
          any_i <= '1';
          if mc = 0 then mp <= mk_piece; mc <= mk_cnt;
          else pp <= mk_piece; pc <= mk_cnt; end if;
        end if;
        if sw(11) = '0' then
          we <= '1'; din <= '0'; ad <= sw(10 downto 0); sw <= sw + 1;
        else
          case st is
            when S_IDLE =>
              if mc /= 0 and mk_go = '0' then
                we <= '1'; din <= '1'; ad <= mp; mp <= mp + 1; mc <= mc - 1;
                if mc = 1 and pc /= 0 then mp <= pp; mc <= pc; pc <= (others => '0'); end if;
              elsif mc = 0 and cs(2) /= cd then
                ad <= unsigned(idx); st <= S_RD; cd <= cs(2);
              end if;
            when S_RD => st <= S_CAP;
            when S_CAP =>
              res_i <= dq; we <= '1'; din <= '0'; ack_i <= not ack_i; st <= S_IDLE;
          end case;
        end if;
      end if;
    end if;
  end process;

  -- synthesis translate_off
  process (clk)
  begin
    if rising_edge(clk) then
      assert not (mk_go = '1' and mc /= 0 and pc /= 0) report "FAIL: dirty map: a third mark while two are in hand" severity error;
    end if;
  end process;
  -- synthesis translate_on
end architecture;
