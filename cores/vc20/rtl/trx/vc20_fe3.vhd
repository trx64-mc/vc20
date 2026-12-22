-- TRX VC-20 core (T350 S11): the Final Expansion 3 (512 KB flash and 512 KB RAM, registers A and B at $9C02 and $9C03). Written for this project (TREX) from the
-- behaviour of VICE's src/vic20/cart/finalexpansion.c (GPL v2 or later); no code of it is used. Flash at 0 of the cartridge's window, RAM at 0x80000.
-- Modes (register A b7:5): 0 start, 1 flash write, 2 super ROM, 3 ROM/RAM, 4 RAM 1, 5 super RAM, 6 RAM 2, 7 nothing. Register B b0-b4 switch RAM123, blocks 1, 2, 3, 5 off,
-- b5 / b6 invert A13 / A14 of the address, b7 switches the registers off. In mode 0 the registers are locked until a write to block 5 (a read of block 5 locks them again).
-- A block that is not the cartridge's answers nothing here ($FF on this machine's bus; VICE returns the last byte on the bus).
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_fe3 is
  port (
    clk, en, reset_n, pwr_clr, cena : in std_logic;
    bus_addr : in  std_logic_vector(15 downto 0);
    bus_wr_n : in  std_logic;
    bus_data : in  std_logic_vector(7 downto 0);
    acc      : out std_logic;                       -- the access (read, or write if bus_wr_n is low) is the cartridge's memory at a
    fl       : out std_logic;                       -- ... and it is the flash
    a        : out std_logic_vector(23 downto 0);
    reg_rd   : out std_logic;
    reg_q    : out std_logic_vector(7 downto 0)
  );
end entity;

architecture rtl of vc20_fe3 is
  signal ra, rb : std_logic_vector(7 downto 0) := (others => '0');
  signal lock_bit : std_logic := '1';
  signal mode : std_logic_vector(2 downto 0);
  signal locked, lk_start, is_io3, is_blk5, wr : std_logic;
  signal blk : std_logic_vector(2 downto 0);        -- 0 RAM123, 1 blk1, 2 blk2, 3 blk3, 5 blk5, 7 none
  signal sel, off, ro0 : std_logic;
  signal bank : std_logic_vector(3 downto 0);
  signal target : std_logic_vector(1 downto 0);     -- 0 none, 1 flash, 2 RAM
  signal faddr : std_logic_vector(18 downto 0);
begin
  mode <= ra(7 downto 5);
  wr <= not bus_wr_n;
  lk_start <= lock_bit when mode = "000" else '0';
  locked <= rb(7) or lk_start;
  is_io3 <= en when bus_addr(15 downto 10) = "100111" else '0';
  is_blk5 <= '1' when bus_addr(15 downto 13) = "101" else '0';
  -- the block of the address
  blk <= "000" when bus_addr(15 downto 12) = "0000" and bus_addr(11 downto 10) /= "00" else
         "001" when bus_addr(15 downto 13) = "001" else
         "010" when bus_addr(15 downto 13) = "010" else
         "011" when bus_addr(15 downto 13) = "011" else
         "101" when bus_addr(15 downto 13) = "101" else "111";
  sel <= ra(1) when blk = "001" else ra(2) when blk = "010" else ra(3) when blk = "011" else ra(4);
  off <= rb(0) when blk = "000" else rb(1) when blk = "001" else rb(2) when blk = "010" else rb(3) when blk = "011" else rb(4);
  ro0 <= ra(0);

  process (blk, mode, sel, wr, ra, ro0, off, en)
  begin
    target <= "00"; bank <= "0000";
    if en = '1' and off = '0' and blk /= "111" then
      if blk = "000" then                                   -- RAM123: bank 0
        if wr = '0' then
          if mode = "011" or mode = "100" or mode = "110" or mode = "010" or mode = "101" then target <= "10"; end if;
        else
          if (mode = "011" or mode = "100" or mode = "110") and ro0 = '0' then target <= "10"; end if;
          if mode = "010" or mode = "101" then target <= "10"; end if;
        end if;
      elsif wr = '0' then
        case mode is
          when "000" => if blk = "101" then target <= "01"; end if;
          when "001" | "010" => target <= "01"; bank <= ra(3 downto 0);
          when "011" => if sel = '1' then target <= "01"; else target <= "10"; bank <= "0001"; end if;
          when "100" => target <= "10"; bank <= "0001";
          when "101" => target <= "10"; bank <= ra(3 downto 0);
          when "110" => target <= "10"; if sel = '1' then bank <= "0010"; else bank <= "0001"; end if;
          when others => null;
        end case;
      else
        case mode is
          when "001" => target <= "01"; bank <= ra(3 downto 0);
          when "011" | "100" => target <= "10"; if sel = '1' then bank <= "0010"; else bank <= "0001"; end if;
          when "000" | "010" | "110" => target <= "10"; bank <= "0001";
          when "101" => target <= "10"; bank <= ra(3 downto 0);
          when others => null;
        end case;
      end if;
    end if;
  end process;

  -- faddr = (addr & 0x1fff) | bank * 0x8000 | base, A13 / A14 inverted by register B (the base is bits 14:13 of the block: blk1 0, blk2 1, blk3 2, blk5 3)
  faddr(12 downto 0) <= bus_addr(12 downto 0);
  faddr(14 downto 13) <= "00" xor (rb(6) & rb(5)) when blk = "000" else
                         "00" xor (rb(6) & rb(5)) when blk = "001" else
                         "01" xor (rb(6) & rb(5)) when blk = "010" else
                         "10" xor (rb(6) & rb(5)) when blk = "011" else
                         "11" xor (rb(6) & rb(5));
  faddr(18 downto 15) <= bank;
  acc <= '1' when target /= "00" else '0';
  fl  <= '1' when target = "01" else '0';
  a   <= "00000" & faddr when target = "01" else "00001" & faddr when target = "10" else (others => '0');
  -- RAM is at 0x80000: bit 19 of the window
  reg_rd <= is_io3 and bus_wr_n and not locked and bus_addr(1);
  reg_q  <= ra when bus_addr(0) = '0' else rb;

  process (clk)
  begin
    if rising_edge(clk) then
      if pwr_clr = '1' or reset_n = '0' then
        ra <= (others => '0'); rb <= (others => '0'); lock_bit <= '1';
      elsif cena = '1' and en = '1' then
        if is_blk5 = '1' then
          if wr = '1' then lock_bit <= '0'; else lock_bit <= '1'; end if;
        end if;
        if is_io3 = '1' and wr = '1' and locked = '0' and bus_addr(1) = '1' then
          if bus_addr(0) = '0' then ra <= bus_data; else rb <= bus_data; end if;
        end if;
      end if;
    end if;
  end process;
end architecture;
